/* SPDX-License-Identifier: MIT */
/* Sending: a descriptor and a list of pieces of memory, the address of the descriptor goes to the register of a queue. */
#include "fw.h"
#include "radio.h"
#include "transmit.h"
#include "hw.h"
enum { QUEUE = 5, QUEUE_START = 0x10800, QUEUE_BUSY = 0x10840, QUEUE_STOP = 0x10880, QUEUE_MODE = 0x109c0, QUEUE_MASK = 0x11000, QUEUE_ACCESS = 0x11040, QUEUE_RETRY = 0x11080, QUEUE_PAUSE = 0x11100,
	ANSWER_POWER = 0x180e8, CLOCK = 0x1054 };
enum { BEACONS = 9, BEACON_MODE = 0x18a2, BEACON_ACCESS = 1 << 20, BEACON_PAUSE = 0x03250000, BEACON_HOW = 0xc10060, WITH_TIME = 0x1000040 };
struct tx descriptor __attribute__((aligned(256)));		/* to their size: see struct desc in hw.h */
struct tx_report report __attribute__((aligned(128)));
static struct tx_part part[TX_MOST];
static struct tx_piece piece[TX_MOST];
static uint32_t open_key[28] = { KEY_OPEN << 16 };	/* the hardware reads this record for every frame; without it the queue stands still */
/* bits per symbol. IEEE 802.11: OFDM 20 us + 4 us per symbol, 16 + 6 bits around the data; HT 36 us, a symbol can be 3.6 us; 802.11b 192 us + the bits */
static const uint16_t ofdm[8] = { 192, 96, 48, 24, 216, 144, 72, 36 }, coded[WIDTHS][10] = {		/* MCS0-9 */
	{ 26, 52, 78, 104, 156, 208, 234, 260, 312, 0 }, { 54, 108, 162, 216, 324, 432, 486, 540, 648, 720 }, { 117, 234, 351, 468, 702, 936, 1053, 1170, 1404, 1560 } };
uint32_t bits_per_symbol(uint32_t rate, uint32_t width) { return coded[width][is_vht(rate) ? rate & 0xf : rate & 7]; }
uint32_t airtime(uint32_t rate, uint32_t width, uint32_t bytes, uint32_t *symbols)
{
	static const uint8_t cck[4] = { 110, 55, 20, 10 };		/* 100 kbit/s */
	uint32_t bits = rate & RATE_HT ? bits_per_symbol(rate, width) : ofdm[rate & 7], head = is_vht(rate) ? 40 : rate & RATE_HT ? 36 : 20;
	*symbols = 0;
	if (!(rate & RATE_HT) && rate & 0x40) return 192 + (bytes * 80 + cck[rate & 3] - 1) / cck[rate & 3];
	*symbols = (22 + 8 * bytes + bits - 1) / bits;
	return head + (rate & RATE_SHORT ? (18 * *symbols + 4) / 5 : 4 * *symbols);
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
static uint8_t carried[2][WIDTHS];			/* frames in each entry of the descriptor */
#ifdef EXPERIMENT
struct { uint32_t mask, at, value; } tx_tweak[6];	/* words of the descriptor for bundles, scripts/tweak.py */
#endif
/*
 * Fills the descriptor for both series and all widths and starts it. bytes[i]: length on the air of the first i + 1 frames. Less wide takes longer, so fewer of them may go then. Padding: VHT
 * fills the last symbol up, the hardware wants to know with how many bytes.
 */
static void go(struct tx *d, const struct tx_plan *plan, uint32_t power, const uint32_t *bytes, uint32_t n, uint32_t bundle)
{
	for (uint32_t i = 0; i < 2 && plan->tries[i]; i++) for (uint32_t width = 0; width <= (plan->rate[i] & RATE_HT ? plan->width : WIDTH_20); width++) {
		struct tx_rate *r = &d->series[i][width];
		uint32_t rate = plan->rate[i], many = n, symbols, time, bits;
		if (is_vht(rate) && !bits_per_symbol(rate, width)) rate--;		/* MCS9 needs 40 MHz */
		while ((time = airtime(rate, width, bytes[many - 1], &symbols)) > TX_LONGEST && many > 1) many--;
		d->tries |= 1u << (24 + 4 * i + width);
		r->time = (power ? power : radio_power_wide(rate, width)) << 20 | 1 << 16 | time;
		r->rate = (rate & 0xff) << 24; r->length = symbols << 20 | bytes[many - 1];
		r->kind = many << 16 | (rate & RATE_HT || !(rate & 0x40)); carried[i][width] = many;
		if (!(rate & RATE_HT)) continue;
		bits = bits_per_symbol(rate, width);
		r->time |= 1u << 30 | (rate & RATE_SHORT ? 1 << 28 : 0);
		if (is_vht(rate)) r->rate |= (symbols * bits - 16) / 8 - bytes[many - 1];
		/* a frame may begin every 8 us, room for that comes from empty words: so many of 4 bytes, rounded as the original does it */
		if (bundle) r->kind = many << 16 | bits * 2 * 27 / (8 * 4 * 25);
	}
	for (uint32_t i = 0; i < 2; i++) d->tries |= (uint32_t)plan->tries[i] << (16 + 4 * i);
#ifdef EXPERIMENT
	if (bundle) for (uint32_t i = 0; i < 6; i++) if (tx_tweak[i].mask) ((uint32_t *)d)[tx_tweak[i].at] = (((uint32_t *)d)[tx_tweak[i].at] & ~tx_tweak[i].mask) | tx_tweak[i].value;
#endif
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
	d->power = (power ? power : radio_power(plan->rate[0])) << 26 | (f[4] & 1 ? (f[0] & 0xc) == 8 ? 0x10060 : 1 << 16 : 1 << 5);
	d->type = (uint32_t)(f[0] | f[1] << 8) << 16 | 0x8000;
	if (f[0] == 0x50) { d->power |= WITH_TIME; d->type = 0x8000; }			/* answer to a search: the hardware fills in the time */
	d->key = 0xffff0000;
	if (secret) hide(d, f, secret);
	len += secret ? TX_SECRET_ADDS + 8 : 4;		/* with the checksum; 4 more if encrypted, as the original does it */
	go(d, plan, power, &len, 1, 0);
}
/* Between two frames: 4 bytes in front of each that say how long it is, and up to 3 behind it, so that the next one begins at a multiple of 4 */
uint32_t bundle_bytes(uint32_t len) { return (4 + len + TX_SECRET_ADDS + 4 + 3) & ~3u; }
void transmit_bundle(const struct tx_frame *frame, uint32_t n, const struct tx_plan *plan, const struct tx_secret *secret)
{
	struct tx *d = fresh(frame[0].data, secret->record);
	static uint32_t upto[TX_MOST];
	uint32_t bytes = 0, number = d->queue & 0xfff;
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *f = frame[i].data;
		uint32_t at = ((uint32_t)(f[22] >> 4 | f[23] << 4) - number) & 0xfff;
		put_part(i, f, frame[i].len, 0x0413, 0x00040000 | (at + 1));
		d->frames[at >> 5 & 1] |= 1u << (at & 31);
		upto[i] = bytes + 4 + frame[i].len + TX_SECRET_ADDS + 4;
		if (is_vht(plan->rate[0])) upto[i] = (upto[i] + 3) & ~3u;
		bytes += bundle_bytes(frame[i].len);
	}
	d->frames_too[0] = d->frames[0]; d->frames_too[1] = d->frames[1];
	d->power = radio_power(plan->rate[0]) << 26 | 1 << 5 | 0x8000;
	hide(d, frame[0].data, secret);
	d->queue |= (uint32_t)plan->width << 16;
	d->w19 = is_vht(plan->rate[0]) ? 0x03000000 : 0x13000000;
	go(d, plan, 0, upto, n, 1);
}
/* How many frames of the bundle were on the air in the last attempt, 0 or 1. Word 21 says how wide it was: 1, 0x10, 0x100. Without an answer nobody knows, then: all n */
uint32_t transmit_carried(uint32_t attempt, uint32_t n)
{
	uint32_t w = report.w0[21], width = w & 0xf ? WIDTH_20 : w & 0xf0 ? WIDTH_40 : WIDTH_80;
	return w ? carried[attempt & 1][width] : n;
}
/* words 16-18: the number of the first frame that the answer is about, and a bit for each one from there on. Bit 31 of word 16: everything arrived */
uint32_t transmit_arrived(uint32_t number)
{
	uint32_t at = (number - report.w0[16]) & 0xfff;
	return at < 64 && report.w0[21] && report.w0[17 + (at >> 5)] >> (at & 31) & 1;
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
	p.rate[0] = rate; p.tries[0] = 8; p.rate[1] = p.tries[1] = p.width = 0;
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
/*
 * The queue for beacons is number 9 as in ath9k, and so are the bits of its mode: it opens at the time of the second timer (2), is for beacons (0x80), and does not wait for a random time. The
 * hardware fills in the time.
 */
static struct tx beacon_descriptor __attribute__((aligned(256)));
static struct tx_report beacon_report __attribute__((aligned(128)));
static struct tx_part beacon_part;
static struct tx_piece beacon_piece;
static uint32_t beacon_given;
void transmit_beacon_start(void)
{
	put(QUEUE_MASK + 4 * BEACONS, 1 << BEACONS); put(QUEUE_ACCESS + 4 * BEACONS, BEACON_ACCESS); put(QUEUE_PAUSE + 4 * BEACONS, BEACON_PAUSE);
	put(QUEUE_RETRY + 4 * BEACONS, 0x8200a); put(QUEUE_MODE + 4 * BEACONS, BEACON_MODE);
	beacon_given = 0;
}
void transmit_beacon_stop(void)
{
	uint32_t from = get(CLOCK);
	put(QUEUE_STOP, 1 << BEACONS);
	while (get(QUEUE_BUSY) >> BEACONS & 1 && get(CLOCK) - from < 2000) ;
	put(QUEUE_STOP, 0);
	beacon_given = 0;
}
uint32_t transmit_beacon_done(void) { barrier(); return !beacon_given || beacon_report.status >> 31; }
void transmit_beacon(const uint8_t *f, uint32_t len, uint32_t rate)
{
	struct tx *d = &beacon_descriptor;
	uint32_t symbols, time = airtime(rate, WIDTH_20, len + 4, &symbols);
	rom_memset(d, 0, sizeof *d); rom_memset(&beacon_report, 0, sizeof beacon_report);
	beacon_piece = (struct tx_piece){ (uint32_t)f, len, 0, 0 }; beacon_part = (struct tx_part){ (uint32_t)&beacon_piece, 0, 0x0c03 << 16 | len, 0x00100000, 0 };
	d->report = (uint32_t)&beacon_report; d->w54 = 1u << 31; d->w55 = 8; d->list = (uint32_t)&beacon_part; d->key_record = (uint32_t)open_key;
	d->queue = BEACONS << 12 | f[22] >> 4 | f[23] << 4; d->packet[0] = d->queue & 0xfff; d->frames[0] = d->frames_too[0] = 1;
	d->w16 = ~0u; d->w18 = d->w19 = 0x10000000; d->key = 0xffff0000;
	d->power = radio_power(rate) << 26 | BEACON_HOW; d->type = 0x80 << 16 | 0x8000;
	d->tries = 1 << 24 | 1 << 16;
	d->series[0][0] = (struct tx_rate){ radio_power(rate) << 20 | 1 << 16 | time, rate << 24, symbols << 20 | (len + 4), 1 << 16 | !(rate & 0x40) };
	barrier();
	beacon_given = 1;
	put(QUEUE_START + 4 * BEACONS, (uint32_t)d);
}
