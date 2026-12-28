/* SPDX-License-Identifier: MIT */
/*
 * Fuzzing (libFuzzer) of what the firmware takes from outside, on a PC: frames from the air in any state of a connection, as a station and as an access point, awake and asleep, and the
 * messages of the host. The hardware is replaced by the functions below. usage: fuzz.sh
 * Input: steps of (kind, length, contents). What lies behind a received frame is poisoned, so reading there is found although the buffer goes on.
 */
#include <stdlib.h>
#include <string.h>
#include <sanitizer/asan_interface.h>
#include "../fw/fw.h"
#include "../fw/receive.h"
#include "../fw/transmit.h"
#include "../fw/station.h"
#include "../fw/keys.h"
#include "../fw/wake.h"
#include "../fw/radio.h"
#include "../fw/ap.h"

static uint32_t now;
static struct rx rx;
static uint32_t waiting;
static const uint8_t *in;
static size_t left;
static uint32_t byte(void) { return left ? left--, *in++ : 0; }
uint32_t get(uint32_t a) { (void)a; return now += 3; }
void put(uint32_t a, uint32_t v) { (void)a; (void)v; }
uint32_t cycles(void) { return now * 80; }
void note(uint32_t what, uint32_t a, uint32_t b) { (void)what; (void)a; (void)b; }
void doze(uint32_t us) { now += us; }
uint32_t rest_crash(uint32_t what) { return what; }
void *rom_memset(void *p, int v, uint32_t n) { return memset(p, v, n); }
/* mailbox: every message in memory of its own */
uint32_t mbox_frames, mbox_bundles;
static uint8_t *room;
uint8_t *mbox_room(void) { free(room); return room = malloc(HTC_ROOM); }
void mbox_send(uint32_t len) { if (len > HTC_ROOM) abort(); }
void mbox_joinable(uint32_t who, uint32_t packet) { if (!who || JOIN_AT + packet > HTC_ROOM) abort(); }
uint32_t mbox_free(void) { return 20; }
uint32_t mbox_idle(void) { return 1; }
void mbox_hold(uint32_t on) { (void)on; }
static uint8_t frames[STATION_ROOM + 8][BUF];
static uint8_t used[STATION_ROOM + 8];
void mbox_done(uint32_t box, uint32_t number) { (void)box; if (number < sizeof used) used[number] = 0; }
/* radio */
uint32_t radio_width = 20;
uint32_t radio_mode_mhz(uint32_t mode) { return mode == 10 ? 80 : mode >= 7 ? 40 : 20; }
uint32_t radio_number(uint32_t mhz) { return mhz < 3000 ? (mhz - 2407) / 5 : (mhz - 5000) / 5; }
uint32_t radio_power(uint32_t rate) { (void)rate; return 30; }
uint32_t radio_strength(uint32_t raw, uint32_t wide) { return raw + wide; }
uint32_t radio_tune(uint32_t f) { return !!f; }
uint32_t radio_tune_wide(uint32_t f, uint32_t m, uint32_t mode) { (void)m; (void)mode; return !!f; }
void radio_allowed(uint32_t dbm, uint32_t gain) { (void)dbm; (void)gain; }
void radio_address(const uint8_t *own, const uint8_t *n, uint32_t number, const uint8_t *mask) { (void)own; (void)n; (void)number; (void)mask; }
uint32_t bluetooth_active(void) { return byte() & 1; }
void bluetooth_divide(uint32_t w) { (void)w; }
uint32_t receive_start(uint32_t f) { (void)f; return 1; }
void receive_filter(uint32_t f) { (void)f; }
void receive_stop(void) { waiting = 0; }
uint32_t receive_waiting(void) { return waiting; }
struct rx *receive_next(void) { return waiting ? &rx : 0; }
void receive_done(void) { waiting = 0; }
/* keys: the hardware finds them by a place in its table */
static const struct tx_record *place[16];
void keys_start(void) { memset(place, 0, sizeof place); }
void keys_set(const uint8_t *mac, uint32_t number, uint32_t group, const struct tx_record *r) { place[(mac[5] + number * 2 + group * 8) % 16] = r; }
const struct tx_record *keys_used(uint32_t p) { return place[p % 16]; }
/* sending: works, or not */
struct transmit_stuck transmit_stuck;
static uint32_t busy;
static volatile uint32_t sink;
static void look(const void *p, uint32_t n) { for (uint32_t i = 0; i < n; i++) sink += ((const uint8_t *)p)[i]; }
void transmit_start(void) { busy = 0; }
void transmit_access(const struct access *a) { look(a, sizeof *a); }
void transmit_begin(const void *f, uint32_t len, const struct tx_plan *p, uint32_t power, const struct tx_secret *s) { look(f, len); look(p, sizeof *p); (void)power; if (s) look(s->record, sizeof *s->record); busy = 1; }
void transmit_bundle(const struct tx_frame *f, uint32_t n, const struct tx_plan *p, const struct tx_secret *s) { if (!n || n > TX_MOST) abort(); for (uint32_t i = 0; i < n; i++) look(f[i].data, f[i].len); look(p, sizeof *p); look(s->record, sizeof *s->record); busy = 1; }
uint32_t transmit_done(uint32_t *ok) { if (!busy) return 1; *ok = byte() & 1; busy = 0; return 1 + byte() % 4; }
uint32_t transmit_arrived(uint32_t n) { (void)n; return byte() & 1; }
uint32_t transmit_carried(uint32_t a, uint32_t n) { (void)a; return n; }
uint32_t transmit(const void *f, uint32_t len, uint32_t r, uint32_t *ok) { look(f, len); (void)r; if (ok) *ok = 1; return 1; }
uint32_t transmit_with(const void *f, uint32_t len, uint32_t r, uint32_t p) { look(f, len); (void)r; (void)p; return 1; }
uint32_t transmit_heard(void) { return 1; }
uint32_t bundle_bytes(uint32_t len) { return (len + 33) & ~3u; }
uint32_t bits_per_symbol(uint32_t rate, uint32_t width) { return 26 * ((rate & 15) + 1) << width; }
uint32_t airtime(uint32_t rate, uint32_t width, uint32_t bytes, uint32_t *symbols) { uint32_t n = bytes * 8 / bits_per_symbol(rate, width) + 1; if (symbols) *symbols = n; return 4 * n + 40; }
void transmit_beacon_start(void) { }
void transmit_beacon_stop(void) { }
void transmit_beacon(const uint8_t *f, uint32_t len, uint32_t rate) { look(f, len); (void)rate; }
uint32_t transmit_beacon_done(void) { return byte() & 1; }

/* All variables of the firmware are in these two sections (fuzz.sh): each input begins with the memory as after loading, so that every find can be repeated alone */
extern uint8_t __start_fwdata[], __stop_fwdata[], __start_fwbss[], __stop_fwbss[];
__attribute__((no_sanitize("address"))) static void fresh(void)
{
	static uint64_t *first;
	uint64_t *d = (uint64_t *)__start_fwdata, *b = (uint64_t *)__start_fwbss;
	size_t nd = (__stop_fwdata - __start_fwdata) / 8, nb = (__stop_fwbss - __start_fwbss) / 8;
	if (!first) { first = malloc(nd * 8); for (size_t i = 0; i < nd; i++) ((volatile uint64_t *)first)[i] = d[i]; }
	for (size_t i = 0; i < nd; i++) ((volatile uint64_t *)d)[i] = first[i];
	for (size_t i = 0; i < nb; i++) ((volatile uint64_t *)b)[i] = 0;
	now = 0; waiting = 0; busy = 0; memset(&transmit_stuck, 0, sizeof transmit_stuck);
}
uint32_t radio_slower;
uint32_t on_air(uint32_t rate, uint32_t width, uint32_t len, uint32_t *symbols) { (void)rate; (void)width; *symbols = len / 24 + 1; return 20 + 4 * *symbols; }
static const uint8_t own[6] = { 2, 0, 0, 0, 0, 1 }, point[6] = { 2, 0, 0, 0, 0, 2 }, other[6] = { 2, 0, 0, 0, 0, 3 }, hotspot[6] = { 2, 0, 0, 0, 0, 4 }, client[6] = { 2, 0, 0, 0, 0, 5 };
static const uint8_t all[6] = { 255, 255, 255, 255, 255, 255 };
static void message(void (*to)(uint8_t *, uint32_t), const uint8_t *d, uint32_t n) { uint8_t *m = malloc(n + 4); memcpy(m, d, n); memset(m + n, 0, 4); to(m, n); free(m); }

static void setup(uint32_t how)
{
	static const uint8_t key[32] = { 1, 2, 3 };
	for (uint32_t i = 0; i < 4; i++) { vdev_stop(i); vdev_delete(i); }
	wake_here(); wake_no_addresses(0); wake_keys(0, 0, 0, 0);
	memset(used, 0, sizeof used); memset(place, 0, sizeof place);
	vdev_create(0, 2, own); vdev_start(0, 2437, 2437, 5, 20, 0);
	peer_create(0, own); peer_create(0, point); peer_assoc(0, point, 1, 0xffffffff, 7); vdev_up(0, 1, point);
	if (how & 1) { peer_key(0, point, 0, 0, 4, key, 16, 0); peer_key(0, point, 1, 1, 4, key + 1, 16, 0); }
	if (how & 2) { vdev_create(1, 1, hotspot); vdev_start(1, 2437, 2437, 5, 20, 0); peer_create(1, hotspot); peer_create(1, client); peer_assoc(1, client, 1, 0xffffffff, 7); vdev_up(1, 0, hotspot);
		if (how & 1) { peer_key(1, client, 0, 0, 4, key + 2, 16, 0); peer_key(1, hotspot, 1, 1, 4, key + 3, 16, 0); } }
	if (how & 4) { static const uint8_t v4[4] = { 10, 0, 0, 2 }, v6[16] = { 0xfe, 0x80, [15] = 1 }; wake_address(4, v4); wake_address(6, v6); wake_events(0, 1, 0xffffffff); if (how & 8) wake_keys(0, key, key + 8, 0); wake_sleep(); }
}
/* a frame from the air. The first bytes choose what a random frame would seldom hit: kind, addresses */
static void air(const uint8_t *d, uint32_t n)
{
	static const uint8_t kinds[16] = { 0x88, 0x08, 0x80, 0x40, 0x50, 0xd0, 0xc0, 0xa0, 0xb0, 0x00, 0x10, 0xc8, 0x48, 0xa4, 0x84, 0x94 };
	const uint8_t *to[4] = { own, all, hotspot, point }, *from[4] = { point, client, other, own };
	uint32_t len;
	if (n < 8) return;
	ASAN_UNPOISON_MEMORY_REGION(rx.data, sizeof rx.data);
	rx.attention = 1u << 31 | (d[2] & 1) | (d[2] & 2 ? 3 << 3 : 0) | (d[2] & 4 ? 1 << 29 : 0) | (d[2] == 0xff ? 1 << 30 : 0);
	rx.frame_start[0] = 6u << 28 | (d[3] & 15);
	for (uint32_t i = 0; i < 10; i++) rx.radio_start[i] = d[4 + i % 4] * 0x01010101u;
	len = 24 + (n - 8);
	if (len > 1690) len = 1690;
	memset(rx.data, 0, 32);
	if (n > 8) memcpy(rx.data + 24, d + 8, len - 24);
	rx.data[0] = kinds[d[0] & 15]; rx.data[1] = d[1];
	memcpy(rx.data + 4, to[d[0] >> 4 & 3], 6); memcpy(rx.data + 10, from[d[0] >> 6], 6); memcpy(rx.data + 16, d[2] & 8 ? hotspot : point, 6);
	rx.data[22] = d[6]; rx.data[23] = d[7];
	memset(rx.data + len, 0, 4);
	len += 4;							/* the checksum */
	if (d[2] & 16) len = d[4] % len;				/* a very short one */
	memcpy(rx.head, rx.data, 128);
	rx.packet_start[0] = len;
	ASAN_POISON_MEMORY_REGION(rx.data + ((len + 7) & ~7u), sizeof rx.data - ((len + 7) & ~7u));
	waiting = 1;
	for (uint32_t i = 0; i < 4 && waiting; i++) station_run();
	if (len >= 26 + 8) { htt_deliver_direct(1, rx.data, len - 4, 40, 5); htt_position(1, rx.data, d[6]); }		/* seldom reached otherwise: only after 64 frames in a row */
	waiting = 0;
	ASAN_UNPOISON_MEMORY_REGION(rx.data, sizeof rx.data);
}
static void data(const uint8_t *d, uint32_t n)				/* the host sends a frame */
{
	uint32_t i = 0, len = n > 1700 ? 1700 : n;
	if (n < 30) return;
	while (i < STATION_ROOM && used[i]) i++;
	if (i == STATION_ROOM) return;
	memcpy(frames[i] + 64, d, len);
	memcpy(frames[i] + 68, d[0] & 1 ? point : d[0] & 2 ? all : client, 6);
	frames[i][64] = d[1] & 1 ? 0x08 : 0xd0; frames[i][65] &= 0x43;
	used[i] = 1;
	if (station_send(d[2] & 1, frames[i] + 64, len, d[3] & 31, d[4] & 1, d[4] & 2, i, i)) used[i] = 0;
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n < 4) return 0;
	fresh();
	setup(d[0]);
	in = d + n - (n > 40 ? 32 : 0); left = n > 40 ? 32 : 0;		/* the end decides about luck when sending */
	d++; n--;
	while (n >= 3) {
		uint32_t kind = d[0] & 15, k = d[1] | (d[2] & 7) << 8;
		d += 3; n -= 3;
		if (k > n) k = n;
		if (kind < 8) air(d, k);
		else if (kind < 10) data(d, k);
		else if (kind == 10) message(wmi_receive, d, k);
		else if (kind == 11) { uint32_t i = 0; while (i < STATION_ROOM && used[i]) i++; if (i < STATION_ROOM && k >= 4 && k < 1780) { memcpy(frames[i], d, k); used[i] = 1; if (!htt_receive(frames[i], k, i)) used[i] = 0; } }
		else if (kind == 12) now += (k + 1) * 5000;
		else if (kind == 13) { if (k & 1) wake_sleep(); else wake_here(); }
		else { scan_run(); ap_run(); seek_run(); power_run(); }
		station_run();
		d += k; n -= k;
	}
	return 0;
}
