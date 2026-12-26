/* SPDX-License-Identifier: MIT */
/* Test bench for the radio: started like a firmware, does what "wl call" orders. */
#include "fw.h"
#include "radio.h"
#include "receive.h"
#include "bluetooth.h"
#include "transmit.h"
void rom_delay(uint32_t), rom_pool(uint32_t, uint32_t, uint32_t);
void radio_allowed(uint32_t, uint32_t);
extern uint32_t no_power, tx_queue;
extern char bss_start[], bss_end[];
__attribute__((section(".text.start"))) void start(void)
{
	irq_off();
	rom_memset(bss_start, 0, bss_end - bss_start);
	for (;;) monitor_run();
}
void resume(void) { irq_off(); for (;;) monitor_run(); }		/* for scripts/takeover: everything in memory is already there */
static uint32_t peek(uint32_t a) { return get(a); }
static uint32_t copy(uint32_t *to, uint32_t from, uint32_t n) { for (uint32_t i = 0; i < n; i++) to[i] = get(from + 4 * i); return n; }
static uint32_t poke(uint32_t a, uint32_t v) { put(a, v); return get(a); }
static uint32_t area[256];
const uint32_t *radio_values[2] = { (const uint32_t *)0x428000, (const uint32_t *)0x42a000 };	/* the host puts them there */
/* our own register writes, like trace/ does it for the vendor's firmware: pairs of address and value from 0x418000; word 0: how many */
static void write_seen(uint32_t a, uint32_t v) { uint32_t n = REG(0x418000); if (n < 12000) { REG(0x418008 + 8 * n) = a; REG(0x41800c + 8 * n) = v; REG(0x418000) = n + 1; } }
static uint32_t watch(void) { REG(0x418000) = 0; REG(0x408580) = REG(0x408584) = REG(0x408588) = (uint32_t)write_seen; return 1; }
/* listens for so many ms: frames by type and subtype (32 + 32 counters), then: complete, checksum errors, strongest signal; beacons of `near`: how many, sum of strengths (first chain, all) */
static uint32_t near[2];				/* address of the access point that some of the tests are about */
static uint32_t heard[80], good[32], bad[32];		/* by rate: 0-15 OFDM, 16-31 CCK */
static void stay(uint32_t us) { uint32_t from = cycles(); while (cycles() - from < us * 80) ; }		/* without touching a bus */
static uint32_t listen(uint32_t ms)
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < 80; i++) heard[i] = 0;
	for (uint32_t i = 0; i < 32; i++) good[i] = bad[i] = 0;
	for (uint32_t t = 0; t < ms;) {
		struct rx *r = receive_next();
		if (!r) { stay(2000); t += 2; continue; }
		uint32_t strength = r->radio_start[0] & 0xff;
		n++;
		(r->attention & 1u << 30 ? bad : good)[r->radio_start[5] & 0x1f]++;
		heard[64] += r->attention >> 31;
		if (r->attention & 1u << 30) heard[65]++; else heard[r->head[0] >> 2 & 0x3f]++;
		if (strength != 0x80 && strength > heard[66]) heard[66] = strength;
		if (r->head[0] == 0x80 && (*(uint32_t *)(r->head + 8) >> 16 | *(uint32_t *)(r->head + 12) << 16) == near[0]) { heard[67]++; heard[68] += strength; heard[69] += r->radio_start[4] & 0xff; }
		receive_done();
	}
	return n;
}
/* the last 24 frames of N ms, 16 words each: attention, how many bytes arrived, radio_start[0], [4], [5], radio_end[16] (time), [19], [20], [21], frame_end, data[0..5] */
static uint32_t shots[24][16], shot;
static uint32_t look(uint32_t ms, uint32_t mask, uint32_t want)
{
	uint32_t until = get(0x1054) + ms * 1000, n = 0;
	shot = 0;
	for (struct rx *r; (r = receive_next()); receive_done()) rom_memset(r->data, 0, sizeof r->data);
	while ((int32_t)(until - get(0x1054)) > 0) {
		struct rx *r = receive_next();
		if (!r) { rom_delay(50); continue; }
		if ((r->attention & mask) == want) {
			uint32_t *d = (uint32_t *)r->data, len = sizeof r->data / 4, *t = shots[shot++ % 24];
			while (len && !d[len - 1]) len--;
			t[0] = r->attention; t[1] = len * 4; t[2] = r->radio_start[0]; t[3] = r->radio_start[4]; t[4] = r->radio_start[5];
			t[5] = r->radio_end[16]; t[6] = r->radio_end[19]; t[7] = r->radio_end[20]; t[8] = r->radio_end[21]; t[9] = r->frame_end;
			for (uint32_t i = 0; i < 6; i++) t[10 + i] = ((uint32_t *)r->head)[i];
			n++;
		}
		rom_memset(r->data, 0, sizeof r->data);
		receive_done();
	}
	return n;
}
/* channel, receive, and note for each good frame: time since the start in ms << 16 | type; bad ones too with bit 15 */
static uint32_t when[256];
static uint32_t timeline(uint32_t freq, uint32_t ms, uint32_t filter)
{
	uint32_t n = 0, start;
	radio_channel(freq); receive_start(filter); start = get(0x1054);
	rom_memset(when, 0, sizeof when);
	for (uint32_t t; (t = (get(0x1054) - start) / 1000) < ms;) {
		struct rx *r = receive_next();
		if (!r) { stay(500); continue; }
		if (n < 256) when[n++] = t << 16 | r->attention >> 30 << 15 | (r->radio_start[0] & 0xff) << 7 | (r->head[0] >> 2 & 0x3f);
		receive_done();
	}
	return n;
}
/* waits for a frame with these bits and leaves it where it is */
static uint32_t catch(uint32_t ms, uint32_t mask, uint32_t want)
{
	uint32_t until = get(0x1054) + ms * 1000;
	while ((int32_t)(until - get(0x1054)) > 0) {
		struct rx *r = receive_next();
		if (r && (r->attention & mask) == want) { rom_delay(3000); return (uint32_t)r; }
		if (r) { rom_memset(r, 0, sizeof *r); receive_done(); }
	}
	return 0;
}
/* asks "which networks are here?" N times and counts the answers to us. asked: sent, never finished, last status, answers, their strongest signal, other good frames, first answer after us */
static uint8_t me[6] __attribute__((aligned(4))) = { 0x02, 0x54, 0x35, 0x38, 0x35, 0x01 };		/* invented, locally administered */
static uint32_t asked[8];
static uint32_t ask(uint32_t n, uint32_t rate, uint32_t power)
{
	static uint8_t f[64] __attribute__((aligned(4)));
	static const uint8_t tail[] = { 0, 0, 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 50, 4, 0x30, 0x48, 0x60, 0x6c };	/* any name; rates */
	rom_memset(asked, 0, sizeof asked); rom_memset(f, 0, sizeof f);
	f[0] = 0x40;
	for (uint32_t i = 0; i < 6; i++) { f[4 + i] = f[16 + i] = 0xff; f[10 + i] = me[i]; }
	for (uint32_t i = 0; i < sizeof tail; i++) f[24 + i] = tail[i];
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	for (uint32_t i = 0; i < n; i++) {
		f[22] = i << 4; f[23] = i >> 4;
		uint32_t s = transmit_with(f, 24 + sizeof tail, rate, power), from = get(0x1054);
		asked[s ? 0 : 1]++; if (s) asked[2] = s;
		while (get(0x1054) - from < 40000) {
			struct rx *r = receive_next();
			if (!r) { stay(100); continue; }
			if (!(r->attention & 1u << 30)) {
				uint32_t mine = r->head[0] == 0x50, strength = r->radio_start[0] & 0xff;
				for (uint32_t k = 0; k < 6; k++) mine &= r->head[4 + k] == me[k];
				if (mine) { if (!asked[3]++) asked[6] = get(0x1054) - from; if (strength != 0x80 && strength > asked[4]) asked[4] = strength; } else asked[5]++;
			}
			receive_done();
		}
	}
	return asked[3];
}
/* beacons of invented networks "T585 power NN", one for each power, in turns, for so many ms: another device sees all of them in the same search and
 * under the same conditions. Powers: four in each word, lowest byte first, 0 = none */
static uint32_t beacon(uint32_t ms, uint32_t rate, uint32_t channel, uint32_t powers, uint32_t more)
{
	static uint8_t f[80] __attribute__((aligned(4)));
	static const uint8_t tail[] = { 100, 0, 0x01, 0, 0, 13, 'T','5','8','5',' ','p','o','w','e','r',' ','0','0', 1, 4, 0x82, 0x84, 0x8b, 0x96, 3, 1, 1 };
	uint32_t from = get(0x1054), n = 0, sent = 0;
	rom_memset(f, 0, sizeof f); f[0] = 0x80;
	for (uint32_t i = 0; i < 6; i++) { f[4 + i] = 0xff; f[10 + i] = f[16 + i] = me[i]; }
	for (uint32_t i = 0; i < sizeof tail; i++) f[32 + i] = tail[i];
	f[32 + sizeof tail - 1] = channel;
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	while (get(0x1054) - from < ms * 1000) {
		uint32_t start = get(0x1054);
		for (uint32_t i = 0; i < 8; i++) {
			uint32_t p = (i < 4 ? powers >> 8 * i : more >> 8 * (i - 4)) & 0xff;
			if (!p) continue;
			*(uint32_t *)(f + 24) = get(0x1054); f[22] = n << 4; f[23] = n >> 4; n++;
			f[15] = f[21] = p; f[49] = '0' + p / 10; f[50] = '0' + p % 10;
			sent += transmit_with(f, 32 + sizeof tail, rate, p) != 0;
		}
		while (get(0x1054) - start < 40000) if (receive_next()) receive_done();
	}
	return sent;
}
/* how many of N empty frames to a station (the own router!) are acknowledged, one attempt each. The address: 4 + 2 bytes, little endian */
static uint32_t acked[8];		/* last status, last failure, then of the frames received meanwhile: acknowledgements to us, to others, other good ones, bad ones, probe answers to us, signal */
static uint32_t ack(uint32_t low, uint32_t high, uint32_t rate, uint32_t power, uint32_t n, uint32_t len)		/* len > 24: data frames, filled up */
{
	static uint8_t f[1600] __attribute__((aligned(16)));
	uint32_t good = 0;
	if (len < 24 || len > sizeof f) len = 24;
	for (uint32_t i = 24; i < len; i++) f[i] = i * 37 ^ i >> 3;
	f[0] = len > 24 ? 0x08 : 0x48; f[1] = len > 24;
	*(uint32_t *)(f + 4) = low; f[8] = high; f[9] = high >> 8;
	for (uint32_t i = 0; i < 6; i++) { f[10 + i] = me[i]; f[16 + i] = f[4 + i]; }
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	put(0x11080 + 4 * 5, 0x82001);
	for (uint32_t i = 0; i < 8; i++) acked[i] = 0;
	for (uint32_t i = 0; i < n; i++) {
		f[22] = i << 4; f[23] = i >> 4;
		acked[0] = transmit_with(f, len, rate, power);
		good += acked[0] >> 24 & 0xf;			/* attempts */
		for (uint32_t t = get(0x1054); get(0x1054) - t < 2000;) {
			struct rx *r = receive_next();
			if (!r) continue;
			uint32_t mine = 1; for (uint32_t k = 0; k < 6; k++) mine &= r->head[4 + k] == me[k];
			if (r->attention & 1u << 30) acked[5]++; else if (r->head[0] == 0xd4) { acked[mine ? 2 : 3]++; if (mine) acked[7] = r->radio_start[0]; } else if (mine) acked[6]++; else acked[4]++;
			receive_done();
		}
	}
	return good;
}
/* beacons of one station in so many ms (a router sends 9.8 per second), and the bad frames meanwhile << 16 */
/*
 * Does the access point hear us? Search requests to all, meant for one network: needs no acknowledgement. result: requests answered | copies of answers << 16 (the
 * access point repeats an answer until it hears our acknowledgement)
 */
static uint32_t hears(uint32_t low, uint32_t high, uint32_t rate, uint32_t power, uint32_t n, uint32_t unused)
{
	static uint8_t f[64] __attribute__((aligned(4)));
	static const uint8_t tail[] = { 0, 0, 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 50, 4, 0x30, 0x48, 0x60, 0x6c };
	uint32_t answered = 0, copies = 0;
	(void)unused;
	rom_memset(f, 0, sizeof f);
	f[0] = 0x40; *(uint32_t *)(f + 16) = low; f[20] = high; f[21] = high >> 8;
	for (uint32_t i = 0; i < 6; i++) { f[4 + i] = 0xff; f[10 + i] = me[i]; }
	for (uint32_t i = 0; i < sizeof tail; i++) f[24 + i] = tail[i];
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	for (uint32_t i = 0; i < n; i++) {
		uint32_t got = 0;
		f[22] = i << 4; f[23] = i >> 4;
		transmit_with(f, 24 + sizeof tail, rate, power);
		for (uint32_t from = get(0x1054); get(0x1054) - from < 30000;) {
			struct rx *r = receive_next();
			if (!r) continue;
			uint32_t mine = !(r->attention & 1u << 30) && r->head[0] == 0x50 && *(uint32_t *)(r->head + 16) == low;
			for (uint32_t k = 0; k < 6; k++) mine &= r->head[4 + k] == me[k];
			got += mine;
			receive_done();
		}
		answered += !!got; copies += got;
	}
	return answered | copies << 16;
}
/*
 * One register with two values, in turns of 8 frames to the access point `near`, so that both see the same air. ab: attempts and acknowledged with the present value, the same with the
 * new one. The baseband is restarted for both alike.
 */
static uint32_t ab[4];
extern struct tx_report report;
static uint32_t compare(uint32_t address, uint32_t value, uint32_t rate, uint32_t power, uint32_t turns, uint32_t mask)
{
	static uint8_t f[128] __attribute__((aligned(16)));
	uint32_t old = address ? get(address) : 0, powers[2] = { power, address ? power : value };	/* address 0: compares two powers instead */
	rom_memset(f, 0, sizeof f); rom_memset(ab, 0, sizeof ab);
	f[0] = 0x08; f[1] = 1;
	*(uint32_t *)(f + 4) = near[0]; f[8] = near[1]; f[9] = near[1] >> 8;
	for (uint32_t i = 0; i < 6; i++) { f[10 + i] = me[i]; f[16 + i] = f[4 + i]; }
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	value = (old & ~mask) | (value & mask);
	for (uint32_t i = 0; i < 2 * turns; i++) {
		uint32_t second = (i ^ i >> 1) & 1;
		if (address) { put(0x1a20c, 0); put(address, second ? value : old); rom_delay(10); put(0x1a20c, 1); }
		rom_delay(500);
		for (uint32_t k = 0; k < 8; k++) {
			uint32_t number = i * 8 + k, s;
			f[22] = number << 4; f[23] = number >> 4;
			s = transmit_with(f, sizeof f, rate, powers[second]);
			ab[2 * second] += s >> 24 & 0xf; ab[2 * second + 1] += report.w0[16] >> 31;
			while (receive_next()) receive_done();
			rom_delay(300);
		}
	}
	if (address) { put(0x1a20c, 0); put(address, old); rom_delay(10); put(0x1a20c, 1); }
	return 1;
}
/* a frame to nobody: two series of attempts. The times in the report show what the hardware makes of them */
static uint32_t series(uint32_t rate0, uint32_t tries0, uint32_t rate1, uint32_t tries1)
{
	static uint8_t f[1024] __attribute__((aligned(16)));
	struct tx_plan p; uint32_t ok, n;
	p.rate[0] = rate0; p.tries[0] = tries0; p.rate[1] = rate1; p.tries[1] = tries1;
	rom_memset(f, 0, sizeof f); f[0] = 8; f[1] = 1; f[4] = 2; f[9] = 0x77;
	for (uint32_t i = 0; i < 6; i++) { f[10 + i] = me[i]; f[16 + i] = f[4 + i]; }
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	transmit_begin(f, sizeof f, &p, 8, 0);
	while (!(n = transmit_done(&ok))) ;
	return n - 1;
}
/*
 * Bundles of `frames` encrypted frames with sent_len bytes to the access point `near`, one series with one attempt. sent[]: answered | done << 16; what the MAC's counter of the time spent sending
 * went up by, over all of them; computed microseconds of one; the last word of the last report; then the whole report.
 */
static uint32_t sent[4 + 32], sent_len = 1000;		/* bytes of each frame, up to 1600 */
static uint32_t bundle(uint32_t rate, uint32_t width, uint32_t frames, uint32_t n, uint32_t rate_too, uint32_t start)
{
	static uint8_t f[8][1600] __attribute__((aligned(16)));
	static struct tx_record record;
	static uint32_t number;
	struct tx_frame list[8];
	struct tx_plan p;
	struct tx_secret secret;
	uint32_t ok, bytes = 0, symbols, from, air;
	p.rate[0] = rate; p.rate[1] = rate_too; p.tries[0] = 1; p.tries[1] = !!rate_too; p.width = width;
	secret.record = &record; secret.number = 1; secret.tid = 0;
	rom_memset(f, 0, sizeof f); rom_memset(sent, 0, sizeof sent); rom_memset(&record, 0, sizeof record);
	record.kind = KEY_CCMP << 16;
	for (uint32_t i = 0; i < 6; i++) { record.to[i] = near[i / 4] >> i % 4 * 8; record.from[i] = me[i]; }
	for (uint32_t i = 0; i < 16; i++) record.key[i] = i * 7;
	if (start & 1) radio_address(me, record.to, 0, (const uint8_t *)"\377\377\377\377\377\377");
	if (start & 3) transmit_start();
	air = get(0x180ec);
	for (uint32_t k = 0; k < n; k++) {
		bytes = 0;
		for (uint32_t i = 0; i < frames; i++, number++) {
			f[i][0] = 8; f[i][1] = 1; f[i][22] = number << 4; f[i][23] = number >> 4;
			for (uint32_t b = 0; b < 6; b++) { f[i][4 + b] = f[i][16 + b] = record.to[b]; f[i][10 + b] = me[b]; }
			list[i].data = f[i]; list[i].len = sent_len; bytes += bundle_bytes(sent_len);
		}
		secret.number += frames;
		transmit_bundle(list, frames, &p, &secret);
		while (!transmit_done(&ok)) ;
		sent[0] += report.status >> 31 << 16;
		for (uint32_t i = 0; i < frames; i++) if (transmit_arrived((number - frames + i) & 0xfff)) { sent[0]++; break; }
		for (from = get(0x1054); get(0x1054) - from < 2000;) while (receive_next()) receive_done();
	}
	sent[1] = get(0x180ec) - air; sent[2] = airtime(rate, width, bytes, &symbols); sent[3] = report.w28[3];
	for (uint32_t i = 0; i < 32; i++) sent[4 + i] = ((uint32_t *)&report)[i];
	return sent[0];
}
/* one bundle for each length: how long the transmitter really ran, in units of its counter */
static uint16_t ran[400];
static uint32_t lengths(uint32_t rate, uint32_t width, uint32_t from, uint32_t step, uint32_t n, uint32_t frames)
{
	for (uint32_t i = 0; i < n && i < 400; i++) { sent_len = from + i * step; bundle(rate, width, frames, 1, 0, 0); ran[i] = sent[1] | (sent[3 + 1 + 21] ? 0x8000 : 0); }
	return n;
}
/* the time of every attempt with bit 0: acknowledged; at `moments`, n of them, pause in microseconds between two frames */
static uint32_t moments[4096];
static uint32_t rhythm(uint32_t rate, uint32_t power, uint32_t n, uint32_t pause)
{
	static uint8_t f[128] __attribute__((aligned(16)));
	uint32_t have = 0, start = get(0x1054);
	rom_memset(f, 0, sizeof f);
	f[0] = 0x08; f[1] = 1; *(uint32_t *)(f + 4) = near[0]; f[8] = near[1]; f[9] = near[1] >> 8;
	for (uint32_t i = 0; i < 6; i++) { f[10 + i] = me[i]; f[16 + i] = f[4 + i]; }
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	for (uint32_t i = 0; have + 8 <= n && get(0x1054) - start < 4000000; i++) {
		f[22] = i << 4; f[23] = i >> 4;
		uint32_t tries = transmit_with(f, sizeof f, rate, power) >> 24 & 0xf, ok = report.w0[16] >> 31;
		if (tries > 8) tries = 8;
		for (uint32_t k = 0; k < tries; k++) moments[have++] = (report.w0[k] & 0x7ffffffe) | (ok && k + 1 == tries);
		while (receive_next()) receive_done();
		rom_delay(pause);
	}
	return have;
}
/* attempts to send and everything received, on one time axis: seen[n] = { 0 attempt (rest: acknowledged at the end, number of it) | 1 received (attention), time, first word of the frame, strength | rate } */
static uint32_t seen[600][4];
static uint32_t beside(uint32_t rate, uint32_t power, uint32_t frames, uint32_t filter)
{
	static uint8_t f[128] __attribute__((aligned(16)));
	uint32_t n = 0;
	rom_memset(f, 0, sizeof f);
	f[0] = 0x08; f[1] = 1; *(uint32_t *)(f + 4) = near[0]; f[8] = near[1]; f[9] = near[1] >> 8;
	for (uint32_t i = 0; i < 6; i++) { f[10 + i] = me[i]; f[16 + i] = f[4 + i]; }
	radio_address(me, me, 0, (const uint8_t *)"\377\377\377\377\377\377"); transmit_start();
	put(0x1803c, filter); if (filter & 0x100) put(0x1810c, ~0u);
	for (uint32_t i = 0; i < frames && n < 570; i++) {
		struct rx *r;
		f[22] = i << 4; f[23] = i >> 4;
		while (receive_next()) receive_done();
		uint32_t tries = transmit_with(f, sizeof f, rate, power) >> 24 & 0xf, ok = report.w0[16] >> 31;
		if (tries > 8) tries = 8;
		seen[n][0] = 4; seen[n][1] = get(0x1804c); seen[n][2] = get(0x1054); seen[n++][3] = i;
		for (uint32_t k = 0; k < tries; k++) { seen[n][0] = 0; seen[n][1] = report.w0[k]; seen[n][2] = ok && k + 1 == tries; seen[n++][3] = k; }
		rom_delay(400);
		while ((r = receive_next()) && n < 598) {
			seen[n][0] = 1 | (r->attention & 0x7fffffff) >> 30 << 1 | (r->packet_start[0] & 0x3fff) << 16; seen[n][1] = r->radio_end[16];
			seen[n][2] = r->head[0] | r->head[1] << 8 | (r->radio_end[18] >> 8 & 0xff) << 16 | (r->head[4] == me[0] && r->head[9] == me[5]) << 31; seen[n++][3] = (r->radio_start[0] & 0xff) | (r->radio_start[5] & 0xff) << 8 | (uint32_t)(r->head[2] | r->head[3] << 8) << 16;	/* strength, rate, reserved time */
			receive_done();
		}
	}
	put(0x1803c, 0x18023f);
	return n;
}
/* everything the receiver notices for some time, errors of the baseband too: at 0x443000, 4 words each: attention | length << 16, time, first word of the frame | error << 16 | 1 << 31: from `near`, strength | rate << 16 */
static uint32_t everything(uint32_t ms, uint32_t filter)
{
	uint32_t n = 0, from = get(0x1054), *o = (uint32_t *)0x443000;
	struct rx *r;
	put(0x1810c, ~0u); put(0x1803c, filter);
	while (receive_next()) receive_done();
	while (get(0x1054) - from < ms * 1000 && n < 3000) {
		if (!(r = receive_next())) continue;
		o[0] = (r->attention & 0x7fffffff) >> 30 | (r->packet_start[0] & 0x3fff) << 16; o[1] = r->radio_end[16];
		o[2] = r->head[0] | r->head[1] << 8 | (r->radio_end[18] >> 8 & 0xff) << 16 | (uint32_t)((r->head[10] | r->head[11] << 8 | r->head[12] << 16 | (uint32_t)r->head[13] << 24) == near[0]) << 31;
		o[3] = (r->radio_start[0] & 0xff) | (r->radio_start[4] & 0xff) << 8 | r->radio_start[5] << 16;
		o += 4; n++; receive_done();
	}
	put(0x1803c, 0x18023f);
	return n;
}
/* how long is the channel free at a time? gaps[]: number of gaps below 28, 60, 120, 240, 362, 1000, 10000 us and longer; then microseconds: free, busy for the baseband, reserved (NAV); longest reservation */
static uint32_t gaps[12];
static uint32_t idle(uint32_t ms)
{
	static const uint16_t limits[7] = { 28, 60, 120, 240, 362, 1000, 10000 };
	uint32_t from = get(0x1054), last = from, now = from, start = 0, was = 0, k;
	for (k = 0; k < 12; k++) gaps[k] = 0;
	while (now - from < ms * 1000) {
		uint32_t clear = get(0x1806c) >> 11 & 1, nav = get(0x18084), is = clear && !nav;
		now = get(0x1054);
		gaps[is ? 8 : !clear ? 9 : 10] += now - last; last = now;
		if (nav > gaps[11]) gaps[11] = nav;
		if (is && !was) start = now;
		if (!is && was) { for (k = 0; k < 7 && now - start >= limits[k]; k++) ; gaps[k]++; }
		was = is;
		while (receive_next()) receive_done();
	}
	return gaps[8];
}
/* noise floor: n measurements as ath9k starts them; floors[]: result (dBm as the register has it) << 16 | milliseconds it took */
static uint32_t floors[32];
static uint32_t noise(uint32_t n, uint32_t limit_ms)
{
	uint32_t done = 0;
	for (uint32_t i = 0; i < n && i < 32; i++) {
		uint32_t from = get(0x1054), v = get(0x1a2c4);
		put(0x1a2c4, v | 1 << 15 | 1 << 17); put(0x1a2c4, get(0x1a2c4) | 2);
		while (get(0x1a2c4) & 2 && get(0x1054) - from < limit_ms * 1000) while (receive_next()) receive_done();
		done += !(get(0x1a2c4) & 2);
		floors[i] = (get(0x19e1c) >> 20 & 0x1ff) << 16 | ((get(0x1054) - from) / 100 & 0xffff);
	}
	return done;
}
/* loads a noise floor into the baseband (half dBm, 9 bits), which is what "the channel is busy" is measured against: ath9k_hw_loadnf */
static uint32_t noise_load(uint32_t half)
{
	uint32_t from = get(0x1054);
	put(0x19e1c, (get(0x19e1c) & ~0x1ffu) | (half & 0x1ff));
	put(0x1a2c4, get(0x1a2c4) & ~(2u | 1 << 15 | 1 << 17));
	put(0x1a2c4, get(0x1a2c4) | 2);
	while (get(0x1a2c4) & 2 && get(0x1054) - from < 300000) while (receive_next()) receive_done();
	return get(0x1054) - from;
}
static uint32_t beacons_of(uint32_t low, uint32_t high, uint32_t ms)
{
	uint32_t from = get(0x1054), good = 0, bad = 0;
	while (get(0x1054) - from < ms * 1000) {
		struct rx *r = receive_next();
		if (!r) { stay(200); continue; }
		if (r->attention & 1u << 30) bad++;
		else if (r->head[0] == 0x80 && *(uint32_t *)(r->head + 8) >> 16 == (low & 0xffff) && *(uint32_t *)(r->head + 12) == (low >> 16 | high << 16)) good++;
		receive_done();
	}
	return good | bad << 16;
}
/* a channel record for the parts of power() */
static struct channel lab_channel = { 2452, 2452, 0, 0, MODE_11G, 20, 0, 0, 40 };
static uint16_t lab_result[2];
/* keeps the linker from dropping what only the host calls */
void *const keep[] __attribute__((used, section(".data.keep"))) = { resume, radio_allowed, beacons_of, hears, compare, bluetooth_share, bluetooth_flags, near, ab, me, &tx_queue, rhythm, moments, beside, seen, series, bundle, sent, &sent_len, lengths, ran, everything, idle, gaps, noise, floors, noise_load, carrier_leak, ack, acked, &no_power, &lab_channel, lab_result, beacon, ask, asked, transmit_with, transmit_start, radio_tune, bluetooth_share, bluetooth_flags, radio_init, radio_channel, radio_calibrate, peek, poke, copy, area, watch, receive_start, receive_next, receive_done, listen, heard, good, bad, look, shots, catch, timeline, when };
