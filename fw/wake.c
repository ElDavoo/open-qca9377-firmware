/* SPDX-License-Identifier: MIT */
/*
 * The host sleeps and the connection stays (Linux: WoWLAN, trigger "any"). The host gives its addresses and the keys of the login, says which events it wants to be woken by, and sleeps
 * as soon as we answer that we are ready. From then on
 * - questions for its addresses (ARP, IPv6 neighbour discovery) are answered here,
 * - a new key for everybody is taken and confirmed here (group key handshake, rekey.c),
 * - what is only for it wakes it, and so does the end of the connection,
 * - the rest of what is for everybody is thrown away.
 * To wake it a pin is pulled down, again and again until something comes from the host. Messages wait until then: the host's controller is off.
 */
#include "fw.h"
#include "station.h"
#include "rekey.h"
#include "wake.h"
enum { CLOCK = 0x1054 };
enum { PIN = 10, SETTING = 0x5068 + 4 * PIN, WHAT = 0xf << 11 | 3 << 5, OUTPUT = 1 << 11 | 1 << 5, IDLE = 2 << 5, HIGH = 0x5004, LOW = 0x5008, DRIVE = 0x501c, RELEASE = 0x5020, PADS = 0xb0c, CLOSED = 1 << 20 };
enum { PULSE = 1000, KEEP_ALIVE = 50000000 };		/* microseconds; an access point may forget who is silent for minutes */
enum { SNAP = 8, ARP = 0x0806, IPV6 = 0x86dd, EAPOL = 0x888e, OWN_FRAMES = 3, OWN_MOST = 100 };
enum { AWAKE, SOON, ASLEEP, CALLING };
static struct {
	uint32_t state, events, reason, since, low, alive, router_every, router_last, v4s, v6s, vdev, keys, renewed;
	uint8_t v4[WAKE_V4][4], v6[WAKE_V6][16];
	struct rekey rekey;
} wake;
struct { uint32_t slept, woken, arp, neighbour, renewed, forged, dropped, pulses, unsent; } wake_counts;
static struct { uint8_t busy, room[8 + 24 + SNAP + OWN_MOST + 8 + 4]; } own[OWN_FRAMES] ALIGNED;

static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void copy(uint8_t *to, const uint8_t *from, uint32_t n) { while (n--) *to++ = *from++; }
static uint32_t same(const uint8_t *a, const uint8_t *b, uint32_t n) { while (n--) if (*a++ != *b++) return 0; return 1; }

void wake_events(uint32_t vdev, uint32_t add, uint32_t bits) { (void)vdev; if (add) wake.events |= bits; else wake.events &= ~bits; }
void wake_router_every(uint32_t seconds) { wake.router_every = seconds > 2000 ? 2000 : seconds; }
void wake_no_addresses(uint32_t vdev) { wake.vdev = vdev; wake.v4s = wake.v6s = 0; }
void wake_address(uint32_t version, const uint8_t *a)
{
	if (version == 4 && wake.v4s < WAKE_V4) copy(wake.v4[wake.v4s++], a, 4);
	if (version == 6 && wake.v6s < WAKE_V6) copy(wake.v6[wake.v6s++], a, 16);
}
void wake_keys(uint32_t vdev, const uint8_t *kek, const uint8_t *kck, uint64_t replay)
{
	wake.keys = !!kek; wake.vdev = vdev;
	if (!kek) { rom_memset(&wake.rekey, 0, sizeof wake.rekey); return; }
	copy(wake.rekey.kek, kek, 16); copy(wake.rekey.kck, kck, 16); wake.rekey.replay = replay; wake.renewed = 0;
}
void wake_status(uint32_t *renewed, uint64_t *replay) { *renewed = wake.renewed; *replay = wake.rekey.replay; }
uint32_t wake_asleep(void) { return wake.state >= ASLEEP; }
uint32_t wake_reason(void) { return wake.reason; }

static void pin(uint32_t low)
{
	wake.low = low; wake.since = get(CLOCK);
	put(low ? LOW : HIGH, 1 << PIN);
	if (low) wake_counts.pulses++;
}
static void pin_off(void) { put(HIGH, 1 << PIN); put(RELEASE, 1 << PIN); put(SETTING, (get(SETTING) & ~WHAT) | IDLE); }
void wake_sleep(void) { wake.state = SOON; wake.reason = ~0u; }
void wake_here(void)
{
	if (wake.state < ASLEEP) return;
	if (wake.state == CALLING) pin_off();
	wake.state = AWAKE;
	mbox_hold(0);
}
void wake_host(uint32_t event, uint32_t reason)
{
	if (wake.state != ASLEEP || !(wake.events >> event & 1)) return;
	wake.state = CALLING; wake.reason = reason; wake_counts.woken++;
	put(PADS, get(PADS) & ~CLOSED);					/* as after a reset: the pin changes for us, but not outside */
	put(HIGH, 1 << PIN); put(SETTING, (get(SETTING) & ~WHAT) | OUTPUT); put(DRIVE, 1 << PIN);
	pin(1);
}
uint32_t wake_run(void)
{
	uint32_t gone = get(CLOCK) - wake.since, alone;
	switch (wake.state) {
	case AWAKE: return LONGEST_REST;
	case SOON:							/* the host has to fetch everything first, also the credit for its command */
		if (!mbox_idle()) return 0;
		htc_suspended(); mbox_hold(1);
		wake.state = ASLEEP; wake.alive = get(CLOCK); wake_counts.slept++;
		return 0;
	case CALLING:
		if (gone < PULSE) return PULSE - gone;
		pin(!wake.low);
		return PULSE;
	}
	if (get(CLOCK) - wake.alive > KEEP_ALIVE && station_link(&alone) != NO_LINK) { wake.alive = get(CLOCK); station_keep(); }
	return LONGEST_REST;
}
/* a frame with data to the access point, for `to` behind it. Result: room for the contents, 0: none */
static uint8_t *prepare(uint32_t *which, uint32_t kind)
{
	for (uint32_t i = 0; i < OWN_FRAMES; i++) {
		uint8_t *f = own[i].room + 8;
		if (own[i].busy) continue;
		*which = i;
		rom_memset(own[i].room, 0, sizeof own[i].room);
		f[24] = f[25] = 0xaa; f[26] = 3; f[30] = kind >> 8; f[31] = kind;
		return f + 24 + SNAP;
	}
	wake_counts.unsent++;
	return 0;
}
static void say(uint32_t which, uint32_t vdev, const uint8_t *to, uint32_t len) { if (!station_say(vdev, to, own[which].room + 8, 24 + SNAP + len, &own[which].busy)) wake_counts.unsent++; }
static uint32_t arp(uint32_t vdev, const uint8_t *p, uint32_t len)
{
	enum { ASKS = 1, ANSWERS = 2 };
	uint32_t i, which;
	uint8_t *a;
	if (len < 28 || be16(p) != 1 || be16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4 || be16(p + 6) != ASKS) return 0;
	for (i = 0; i < wake.v4s && !same(p + 24, wake.v4[i], 4); i++) ;
	if (i == wake.v4s) return 0;
	if (!(a = prepare(&which, ARP))) return 1;
	copy(a, p, 8); a[7] = ANSWERS;
	copy(a + 8, station_mac(vdev), 6); copy(a + 14, wake.v4[i], 4); copy(a + 18, p + 8, 10);
	say(which, vdev, p + 8, 28);
	wake_counts.arp++;
	return 1;
}
/* checksum of ICMPv6: addresses, length and kind of the contents belong to it */
static uint32_t sum(const uint8_t *ip, uint32_t len)
{
	uint32_t s = len + 58;
	for (uint32_t i = 8; i < 40 + len; i += 2) s += be16(ip + i);
	s = (s & 0xffff) + (s >> 16); s += s >> 16;
	return ~s & 0xffff;
}
enum { SOLICITATION = 135, ADVERTISEMENT = 136, ROUTER = 134 };
static uint32_t icmp6(const uint8_t *p, uint32_t len) { return len >= 48 && p[0] >> 4 == 6 && p[6] == 58 && 40u + be16(p + 4) <= len && p[7] == 255 ? p[40] : 0; }
static uint32_t neighbour(uint32_t vdev, const uint8_t *p, uint32_t len, const uint8_t *from)
{
	static const uint8_t everybody[16] = { 0xff, 2, [15] = 1 };
	uint32_t i, which, unknown = 1;
	uint8_t to[6] = { 0x33, 0x33, 0, 0, 0, 1 }, *a;
	if (icmp6(p, len) != SOLICITATION || be16(p + 4) < 24 || p[41]) return 0;
	for (i = 0; i < wake.v6s && !same(p + 48, wake.v6[i], 16); i++) ;
	if (i == wake.v6s) return 0;
	if (sum(p, be16(p + 4)) != 0 || !(a = prepare(&which, IPV6))) return 1;
	for (uint32_t k = 8; k < 24; k++) if (p[k]) unknown = 0;	/* no address yet: it only wants to know whether somebody has this one */
	a[0] = 0x60; a[5] = 32; a[6] = 58; a[7] = 255;
	copy(a + 8, wake.v6[i], 16); copy(a + 24, unknown ? everybody : p + 8, 16);
	a[40] = ADVERTISEMENT; a[44] = unknown ? 0x20 : 0x60;		/* asked for, replaces what you know */
	copy(a + 48, wake.v6[i], 16);
	a[64] = 2; a[65] = 1; copy(a + 66, station_mac(vdev), 6);
	uint32_t s = sum(a, 32); a[42] = s >> 8; a[43] = s;
	if (!unknown) copy(to, be16(p + 4) >= 32 && p[64] == 1 && p[65] == 1 ? p + 66 : from, 6);
	say(which, vdev, to, 72);
	wake_counts.neighbour++;
	return 1;
}
static uint32_t login(uint32_t vdev, const uint8_t *bssid, const uint8_t *p, uint32_t len)
{
	struct new_key k;
	uint32_t which = 0, what;
	uint8_t *a;
	if (!wake.keys) { wake_host(WAKE_PATTERN, BECAUSE_LOGIN); return 1; }
	if (!(a = prepare(&which, EAPOL))) return 0;			/* the access point asks again */
	what = rekey_message(&wake.rekey, p, len, &k, a);
	if (what == REKEY_YES) {
		peer_key(vdev, bssid, k.index, 1, 4, k.key, k.len, k.received);
		say(which, vdev, bssid, REKEY_ANSWER);
		wake.renewed++; wake_counts.renewed++;
	} else if (what == REKEY_NO) wake_counts.forged++;
	else wake_host(WAKE_KEY, BECAUSE_KEY);
	return what == REKEY_HOST;
}
uint32_t wake_data(uint32_t vdev, const uint8_t *f, uint32_t head, uint32_t len)
{
	const uint8_t *p = f + head;
	uint32_t many = f[4] & 1, bundle = f[0] & 0x80 && f[head - 2] & 0x80, kind = 0;		/* several packets in one frame: no header that we know at its start */
	if (len >= head + SNAP && !bundle && p[0] == 0xaa && p[1] == 0xaa) { kind = be16(p + 6); p += SNAP; len -= head + SNAP; }
	if (kind == ARP && arp(vdev, p, len)) return 0;
	if (kind == IPV6 && neighbour(vdev, p, len, f + 16)) return 0;
	if (kind == EAPOL) return login(vdev, f + 10, p, len);
	if (!many) { wake_host(WAKE_PATTERN, BECAUSE_PATTERN); return 1; }
	if (kind == IPV6 && icmp6(p, len) == ROUTER && (!wake.router_last || get(CLOCK) - wake.router_last > wake.router_every * 1000000)) {
		wake.router_last = get(CLOCK) | 1;
		wake_host(WAKE_ROUTER, BECAUSE_ROUTER);
		return 1;
	}
	wake_counts.dropped++;
	return 0;
}
uint32_t wake_management(uint32_t vdev, const uint8_t *f, uint32_t len)
{
	enum { BEACON = 0x80, DISASSOC = 0xa0, DEAUTH = 0xc0, ACTION = 0xd0, NEW_CHANNEL = 37, NEW_CHANNEL_WIDE = 60, BUNDLES = 3, STILL_THERE = 8 };
	(void)vdev;
	switch (f[0]) {
	case DEAUTH: wake_host(WAKE_DEAUTH, BECAUSE_DEAUTH); return 1;
	case DISASSOC: wake_host(WAKE_DISASSOC, BECAUSE_DISASSOC); return 1;
	case ACTION: {
		uint32_t at = f[1] & 0x40 && len > 32 ? 32 : 24, what = at < len ? f[at] : 0;
		if (f[4] & 1 || (what != BUNDLES && what != STILL_THERE)) return 0;
		wake_host(WAKE_PATTERN, BECAUSE_PATTERN);
		return 1;
	}
	case BEACON:
		for (const uint8_t *e = f + 36, *end = f + len; e + 2 <= end && e + 2 + e[1] <= end; e += 2 + e[1]) if (*e == NEW_CHANNEL || *e == NEW_CHANNEL_WIDE) { wake_host(WAKE_CHANNEL, BECAUSE_CHANNEL); return 1; }
	}
	return 0;
}
