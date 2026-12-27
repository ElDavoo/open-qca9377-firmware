/* SPDX-License-Identifier: MIT */
/*
 * Access point. The host writes the frames for logging in; we send the beacons and answer those who search, from templates that the host gives. Which stations sleep and what waits for them
 * is known in station.c; the beacon says it.
 */
#include "fw.h"
#include "station.h"
#include "transmit.h"
#include "ap.h"
/*
 * The chip has two clocks. As a client the first one follows the access point, so our own beacons use the second one, and it is also what they tell. Timer 0 belongs to the first clock, 1 and 2 to
 * the one that WHICH says, and the second clock has a timer of its own for the time of the beacon.
 */
enum { CLOCK = 0x10d4, CLOCK_HIGH = 0x10d8, MISC = 0x18120, NEXT = 0x1064, PERIOD = 0x1084, NEXT_OWN = 0x10dc, PERIOD_OWN = 0x10fc, TIMERS = 0x10bc, TIMERS_ON = 0x64006, TIMERS_OWN = 0x1134, WHICH = 0x1150, SECOND_CLOCK = 6 };
/* microseconds: the hardware may fetch the beacon so long before it is due; we have it ready so long before */
enum { UNIT = 1024, FETCH = 512, ALARM = 5120, READY = 4000, AFTER = 1500 };
enum { ROOM = 768, SSID = 32, ANSWERS = 4, PROBE_ANSWER = 0x50, HIDDEN = 1, WPS = 0x0050f204, P2P = 0x506f9a09 };
static struct { uint32_t on, vdev, interval, dtim, count, next, group, len, tim, answer_len, hidden, ssid_len, number, moves; uint8_t ssid[SSID]; } ap;
struct { uint32_t beacons, late, asked, answered, busy; } ap_counts;
static uint8_t beacon[ROOM] ALIGNED, answer[ROOM] ALIGNED, air[ROOM + 8] ALIGNED;
static struct { uint8_t busy, frame[ROOM]; } answers[ANSWERS] ALIGNED;
static void copy(uint8_t *to, const uint8_t *from, uint32_t n) { while (n--) *to++ = *from++; }

void ap_network(uint32_t vdev, uint32_t interval, uint32_t dtim, uint32_t flags, const uint8_t *ssid, uint32_t len)
{
	if (ap.on && ap.vdev != vdev) return;
	ap.vdev = vdev; ap.interval = (interval ? interval : 100) * UNIT; ap.dtim = dtim ? dtim : 1; ap.hidden = flags & HIDDEN;
	ap.ssid_len = len > SSID ? SSID : len; copy(ap.ssid, ssid, ap.ssid_len);
}
/* does it announce another channel? The elements begin behind the time, the interval and the capabilities */
static uint32_t moving(const uint8_t *f, uint32_t len)
{
	enum { ELEMENTS = 36, CHANNEL_SWITCH = 37, CHANNEL_SWITCH_MORE = 60 };
	for (uint32_t i = ELEMENTS; i + 2 <= len; i += 2 + f[i + 1]) if (f[i] == CHANNEL_SWITCH || f[i] == CHANNEL_SWITCH_MORE) return 1;
	return 0;
}
/* tim: where the element with the sleeping stations is; the host leaves room for one with a single byte */
void ap_beacon(uint32_t vdev, const uint8_t *f, uint32_t len, uint32_t tim) { if (vdev == ap.vdev && len <= ROOM && tim + 6 <= len) { copy(beacon, f, len); ap.tim = tim; ap.len = len; ap.moves = moving(f, len); } }
void ap_answer(uint32_t vdev, const uint8_t *f, uint32_t len) { if (vdev == ap.vdev && len <= ROOM) { copy(answer, f, len); ap.answer_len = len; } }
static void timers_off(void) { put(TIMERS, get(TIMERS) & ~7u); put(TIMERS_OWN, get(TIMERS_OWN) & ~1u); }
void ap_up(uint32_t vdev)
{
	uint64_t now;
	uint32_t low;
	if (vdev != ap.vdev || !ap.len || !ap.interval) return;
	do { low = get(CLOCK_HIGH); now = (uint64_t)low << 32 | get(CLOCK); } while (get(CLOCK_HIGH) != low);
	ap.next = (now / ap.interval + 2) * ap.interval;
	transmit_beacon_start();
	timers_off();
	put(WHICH, (get(WHICH) | SECOND_CLOCK) & 0xffff);
	put(NEXT + 4, ap.next - FETCH); put(NEXT + 8, ap.next - ALARM); put(NEXT, ap.next); put(NEXT_OWN, ap.next);
	for (uint32_t i = 0; i < 3; i++) put(PERIOD + 4 * i, ap.interval);
	put(PERIOD_OWN, ap.interval);
	put(MISC, get(MISC) | 8);
	put(TIMERS, get(TIMERS) | TIMERS_ON); put(TIMERS_OWN, get(TIMERS_OWN) | 1);		/* without the last one nothing at all is sent any more: it all seems to come too late for the next beacon */
	ap.count = 0; ap.group = 0; ap.on = 1;
}
void ap_down(uint32_t vdev)
{
	if (!ap.on || vdev != ap.vdev) return;
	timers_off();
	transmit_beacon_stop();
	ap.on = 0;
}
uint32_t ap_on(void) { return ap.on; }
static void prepare(void)
{
	uint8_t map[TIM_BYTES], *t;
	uint32_t group = 0, n = 0, old = beacon[ap.tim + 1] + 2, tail;
	rom_memset(map, 0, sizeof map);
	station_waiting(ap.vdev, map, &group);
	for (uint32_t i = 0; i < TIM_BYTES; i++) if (map[i]) n = i;
	copy(air, beacon, ap.tim);
	air[22] = ap.number << 4; air[23] = ap.number >> 4; ap.number++;
	t = air + ap.tim;
	t[0] = 5; t[1] = 4 + n; t[2] = ap.count; t[3] = ap.dtim; t[4] = !ap.count && group;
	copy(t + 5, map, n + 1);
	tail = ap.tim + 6 + n;
	copy(air + tail, beacon + ap.tim + old, ap.len - ap.tim - old);
	ap.group = !ap.count && group ? 1 : 0;
	transmit_beacon(air, tail + ap.len - ap.tim - old, station_slow(ap.vdev));
	ap_counts.beacons++;
	if (ap.moves) wmi_beacon_sent(ap.vdev);				/* the host then gives us the next one, with a smaller number */
	ap.count = ap.count ? ap.count - 1 : ap.dtim - 1;
}
void ap_run(void)
{
	if (!ap.on) return;
	/* what is for everybody follows right behind the beacon that has announced it: then all are awake */
	if (ap.group && (int32_t)(get(CLOCK) - (ap.next - ap.interval)) > 0 && (transmit_beacon_done() || (int32_t)(get(CLOCK) - (ap.next - ap.interval)) > 10000)) { ap.group = 0; station_release_group(ap.vdev); }
	if ((int32_t)(ap.next - get(CLOCK)) > READY) return;
	if (!transmit_beacon_done()) { ap_counts.late++; transmit_beacon_stop(); transmit_beacon_start(); }
	if ((int32_t)(ap.next - get(CLOCK)) > 0) prepare(); else ap_counts.late++;
	ap.next += ap.interval;
}
/* how long nothing has to be done here, in microseconds */
uint32_t ap_wait(void)
{
	int32_t t = ap.next - get(CLOCK) - READY;
	if (!ap.on) return ~0u;
	if (ap.group) return AFTER;
	return t > 100 ? t : 0;
}
/* Somebody searches. Result: whether the host wants to know: only for WPS and Wi-Fi Direct */
uint32_t ap_request(const uint8_t *f, uint32_t len)
{
	const uint8_t *end = f + len;
	uint32_t host = 0, meant = 0;
	if (!ap.on || !ap.answer_len) return 1;
	ap_counts.asked++;
	for (const uint8_t *e = f + 24; e + 2 <= end && e + 2 + e[1] <= end; e += 2 + e[1]) {
		if (*e == 0) {
			if (!e[1]) meant = !ap.hidden;
			else if (e[1] == ap.ssid_len) { meant = 1; for (uint32_t i = 0; i < e[1]; i++) if (e[2 + i] != ap.ssid[i]) meant = 0; }
		} else if (*e == 0xdd && e[1] >= 4) { uint32_t kind = e[2] << 24 | e[3] << 16 | e[4] << 8 | e[5]; if (kind == WPS || kind == P2P) host = 1; }
	}
	if (!meant || host) return host;
	for (uint32_t i = 0; i < ANSWERS; i++) if (!answers[i].busy) {
		uint8_t *a = answers[i].frame;
		copy(a, answer, ap.answer_len);
		a[0] = PROBE_ANSWER; a[1] = 0; copy(a + 4, f + 10, 6);
		if (station_own(ap.vdev, a, ap.answer_len, &answers[i].busy)) ap_counts.answered++;
		return 0;
	}
	ap_counts.busy++;
	return 0;
}
