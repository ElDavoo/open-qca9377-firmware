/* SPDX-License-Identifier: MIT */
/* Sending: a descriptor and a list of pieces of memory, the address of the descriptor goes to the register of a queue. */
#include "fw.h"
#include "radio.h"
#include "transmit.h"
#include "hw.h"
enum { QUEUE = 5, QUEUE_START = 0x10800, QUEUE_BUSY = 0x10840, QUEUE_STOP = 0x10880, QUEUE_MODE = 0x109c0, QUEUE_MASK = 0x11000, QUEUE_ACCESS = 0x11040, QUEUE_RETRY = 0x11080, QUEUE_PAUSE = 0x11100,
	ANSWER_POWER = 0x180e8, CLOCK = 0x1054 };
struct tx descriptor __attribute__((aligned(16)));
struct tx_report report __attribute__((aligned(16)));
static struct tx_part part[TX_MOST];
static struct tx_piece piece[TX_MOST];
static uint32_t open_key[28] = { KEY_OPEN << 16 };	/* the hardware reads this record for every frame; without it the queue stands still */
/* bits per symbol. IEEE 802.11: OFDM 20 us + 4 us per symbol, 16 + 6 bits around the data; HT 36 us, a symbol can be 3.6 us; 802.11b 192 us + the bits */
static const uint16_t ofdm[8] = { 192, 96, 48, 24, 216, 144, 72, 36 }, ht[8] = { 26, 52, 78, 104, 156, 208, 234, 260 };
uint32_t airtime(uint32_t rate, uint32_t bytes, uint32_t *symbols)
{
	static const uint8_t cck[4] = { 110, 55, 20, 10 };		/* 100 kbit/s */
	uint32_t bits = rate & RATE_HT ? ht[rate & 7] : ofdm[rate & 7];
	*symbols = 0;
	if (!(rate & RATE_HT) && rate & 0x40) return 192 + (bytes * 80 + cck[rate & 3] - 1) / cck[rate & 3];
	*symbols = (22 + 8 * bytes + bits - 1) / bits;
	return rate & RATE_SHORT ? 36 + (18 * *symbols + 4) / 5 : (rate & RATE_HT ? 36 : 20) + 4 * *symbols;
}
void transmit_start(void)
{
	put(ANSWER_POWER, radio_power(RATE_1M) << 24 | 0x3f << 16 | radio_power(RATE_24M) << 8 | radio_power(RATE_1M));	/* acknowledgements */
	put(QUEUE_MASK + 4 * QUEUE, 1 << QUEUE);
	/*
	 * Waits 3 slots + a random number up to 15, twice as many after each failure, up to 1023. The growing is a separate switch (as in ath9k), and without it all
	 * eight attempts are over within 2 ms: whatever disturbed the first one, somebody we do not hear, disturbs them all.
	 */
	put(QUEUE_ACCESS + 4 * QUEUE, 3 << 20 | 1023 << 10 | 15);
	put(QUEUE_PAUSE + 4 * QUEUE, 0x01001002);
	put(QUEUE_RETRY + 4 * QUEUE, 0x8200a);
	put(QUEUE_MODE + 4 * QUEUE, 0xa00);
}
static uint32_t begun;
static void go(struct tx *d, const struct tx_plan *plan, uint32_t power, uint32_t bytes, uint32_t n)
{
	for (uint32_t i = 0; i < 2 && plan->tries[i]; i++) {
		struct tx_rate *r = &d->series[i][0];
		uint32_t rate = plan->rate[i], symbols, time = airtime(rate, bytes, &symbols);
		d->tries |= 1u << (24 + 4 * i) | (uint32_t)plan->tries[i] << (16 + 4 * i);
		r->time = (power ? power : radio_power(rate)) << 20 | 1 << 16 | time;
		r->rate = rate << 24; r->length = symbols << 20 | bytes;
		r->kind = n << 16 | (rate & RATE_HT || !(rate & 0x40));
		if (rate & RATE_HT) {
			r->time |= 1u << 30 | (rate & RATE_SHORT ? 1 << 28 : 0);
			/* a frame may begin every 8 us, room for that comes from empty words: so many of 4 bytes, rounded as the original does it */
			if (n) r->kind = n << 16 | ht[rate & 7] * 2 * 27 / (8 * 4 * 25);
		}
	}
	barrier();
	begun = get(CLOCK);
	put(QUEUE_START + 4 * QUEUE, (uint32_t)d);
}
static struct tx *fresh(const uint8_t *f, const struct tx_record *record)
{
	struct tx *d = &descriptor;
	rom_memset(d, 0, sizeof *d); rom_memset(&report, 0, sizeof report);
	d->report = (uint32_t)&report; d->w54 = 1u << 31; d->w55 = 8;
	d->list = (uint32_t)part; d->key_record = record ? (uint32_t)record : (uint32_t)open_key; d->queue = QUEUE << 12 | f[22] >> 4 | f[23] << 4;
	d->w16 = ~0u; d->w18 = d->w19 = 0x10000000;
	return d;
}
static void put_part(uint32_t i, const uint8_t *frame, uint32_t len, uint32_t kind, uint32_t w3)
{
	piece[i].data = (uint32_t)frame; piece[i].length = len; piece[i].next = piece[i].w3 = 0;
	part[i].piece = (uint32_t)&piece[i]; part[i].next = part[i].w4 = 0; part[i].length = kind << 16 | (kind == 0x0413 ? len + TX_SECRET_ADDS : len); part[i].w3 = w3;
	if (i) part[i - 1].next = part[i - 1].w4 = (uint32_t)&part[i];
}
static void hide(struct tx *d, const uint8_t *f, const struct tx_secret *secret)
{
	d->packet[0] = secret->number; d->packet[1] = secret->number >> 32;
	d->power |= 0x80000;
	d->type = 0x4088u << 16 | (uint32_t)(f[1] & 0xb) << 24 | 0x8000;			/* data with a traffic class, encrypted */
	d->key = secret->tid << 16;
}
void transmit_begin(const void *frame, uint32_t len, const struct tx_plan *plan, uint32_t power, const struct tx_secret *secret)
{
	const uint8_t *f = frame;
	struct tx *d = fresh(f, secret ? secret->record : 0);
	uint32_t number = d->queue & 0xfff;
	put_part(0, f, len, secret ? 0x0413 : 0x0c03, secret ? 0x00040000 | number : 0x00100000);
	d->frames[0] = d->frames_too[0] = 1; d->packet[0] = number;
	d->power = (power ? power : radio_power(plan->rate[0])) << 26 | (f[4] & 1 ? 1 << 16 : 1 << 5);
	d->type = (uint32_t)(f[0] | f[1] << 8) << 16 | 0x8000;
	d->key = 0xffff0000;
	if (secret) hide(d, f, secret);
	go(d, plan, power, len + (secret ? TX_SECRET_ADDS + 8 : 4), 1);		/* with the checksum; 4 more if encrypted, as the original does it */
}
/* Between two frames: 4 bytes in front of each that say how long it is, and up to 3 behind it, so that the next one begins at a multiple of 4 */
uint32_t bundle_bytes(uint32_t len) { return (4 + len + TX_SECRET_ADDS + 4 + 3) & ~3u; }
void transmit_bundle(const struct tx_frame *frame, uint32_t n, const struct tx_plan *plan, const struct tx_secret *secret)
{
	struct tx *d = fresh(frame[0].data, secret->record);
	uint32_t bytes = 0, number = d->queue & 0xfff;
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *f = frame[i].data;
		uint32_t at = ((uint32_t)(f[22] >> 4 | f[23] << 4) - number) & 0xfff;
		put_part(i, f, frame[i].len, 0x0413, 0x00040000 | (at + 1));
		d->frames[at >> 5 & 1] |= 1u << (at & 31);
		bytes += i + 1 < n ? bundle_bytes(frame[i].len) : 4 + frame[i].len + TX_SECRET_ADDS + 4;
	}
	d->frames_too[0] = d->frames[0]; d->frames_too[1] = d->frames[1];
	d->power = radio_power(plan->rate[0]) << 26 | 1 << 5 | 0x8000;
	hide(d, frame[0].data, secret);
	d->w19 = 0x13000000;
	go(d, plan, 0, bytes, n);
}
/* words 16-18: the number of the first frame that the answer is about, and a bit for each one from there on. Bit 31 of word 16: everything arrived */
uint32_t transmit_arrived(uint32_t number)
{
	uint32_t at = (number - report.w0[16]) & 0xfff;
	return at < 64 && report.w0[21] & 1 && report.w0[17 + (at >> 5)] >> (at & 31) & 1;
}
uint32_t transmit_done(uint32_t *acknowledged)
{
	uint32_t s = *(volatile uint32_t *)&report.status, from;
	*acknowledged = 0;
	if (s >> 31) { *acknowledged = report.w0[16] >> 31; return (s >> 24 & 0xf) + 1; }
	if (get(CLOCK) - begun < 200000) return 0;
	put(QUEUE_STOP, 1 << QUEUE);				/* the channel is never free: give up */
	for (from = get(CLOCK); get(QUEUE_BUSY) >> QUEUE & 1 && get(CLOCK) - from < 10000;) ;
	put(QUEUE_STOP, 0);
	return 1;
}
uint32_t transmit_with(const void *frame, uint32_t len, uint32_t rate, uint32_t power)
{
	struct tx_plan p;
	uint32_t ok;
	p.rate[0] = rate; p.tries[0] = 8; p.rate[1] = p.tries[1] = 0;
	if (!power) return 0;
	transmit_begin(frame, len, &p, power, 0);
	while (!transmit_done(&ok)) ;
	return report.status >> 31 ? report.status : 0;
}
uint32_t transmit(const void *frame, uint32_t len, uint32_t rate, uint32_t *acknowledged)
{
	uint32_t s = transmit_with(frame, len, rate, radio_power(rate));
	*acknowledged = s && report.w0[16] >> 31;
	return s >> 24 & 0xf;
}
