/* SPDX-License-Identifier: MIT */
/* WMI, commands of the host and our events: u32 number, then tagged parts: u16 length, u16 tag, contents */
#include "fw.h"
#include "station.h"
#include "radio.h"
#include "transmit.h"
#include "ap.h"
#include "wake.h"
enum { EV_ROAM = 0xb001, NO_BEACONS = 2, INACTIVE = 3, TRIGGERS = 4 };
enum { EV_GONE = 0x6001, TAG_GONE = 43 };
/* the host sleeps, see wake.c */
enum { EV_WOKEN = 0x13001, EV_NEW_KEY = 0x19001, EV_FOUND = 0x18001, TAG_WOKEN = 49, TAG_NEW_KEY = 59, TAG_FOUND = 191 };
enum { CMD_WAKE_PATTERN = 0x13001, CMD_WAKE_EVENTS = 0x13003, CMD_SLEEP, CMD_AWAKE, CMD_ADDRESSES = 0x17001, CMD_KEYS = 0x19001, KEYS_ON = 1 << 24, KEYS_OFF = 1 << 25, KEYS_STATUS = 1 << 26, CMD_SEEK = 0x18001, SEEK_BEGINS = 2, ROUTER_PATTERN = 6, LISTEN = 4 };
enum { EV_SERVICE_READY = 1, EV_READY = 2, EV_SERVICES_TOO = 3, EV_SCAN = 0x3001, EV_CHANNEL_INFO = 0x4002, EV_PULSE = 0x4003, EV_STARTED = 0x5001, EV_STOPPED = 0x5002, EV_KEY = 0x5003, EV_MANAGEMENT = 0x7001, EV_BEACON_SENT = 0x7004, EV_ECHO = 0x1d001, EV_PARTNER = 0x20001 };
enum { CMD_INIT = 1, CMD_START_SCAN = 0x3001, CMD_STOP_SCAN = 0x3002, CMD_CHANNELS = 0x3003, CMD_VDEV_CREATE = 0x5001, CMD_VDEV_DELETE, CMD_VDEV_START, CMD_VDEV_RESTART, CMD_VDEV_UP, CMD_VDEV_STOP,
	CMD_BEACON = 0x7003, CMD_ANSWER = 0x7007, CMD_VDEV_DOWN = 0x5007, CMD_VDEV_PARAM, CMD_KEY, CMD_ACCESS = 0x500d, CMD_PEER_CREATE = 0x6001, CMD_PEER_DELETE, CMD_PEER_PARAM = 0x6004, CMD_PEER_ASSOC, CMD_POWER_MODE = 0x9001, CMD_POWER_PARAM, CMD_SERVICE = 0xe001, CMD_SUSPEND = 0x11001, CMD_ECHO = 0x1d001, CMD_HANG = 0x1d008, STAND_STILL = 6 };
_Static_assert(CMD_VDEV_STOP == 0x5006 && CMD_VDEV_PARAM == 0x5008 && CMD_KEY == 0x5009 && CMD_PEER_DELETE == 0x6002, "numbers that follow from the order");
enum { TAG_ARRAY_U32 = 16, TAG_ARRAY_BYTES = 17, TAG_ARRAY_STRUCT = 18, TAG_ARRAY_FIXED = 19, TAG_CHANNEL_INFO = 38, TAG_CHANNEL = 80, TAG_SERVICES_TOO = 559, TAG_SERVICE_READY = 32, TAG_REG_CAPS = 33, TAG_READY = 35, TAG_SCAN_EVENT = 36, TAG_PARTNER = 202,
	TAG_ROAM = 48, TAG_PULSES = 39, TAG_BEACON_SENT = 222, TAG_MANAGEMENT = 44, TAG_START_SCAN = 77, TAG_STARTED = 40, TAG_STOPPED = 41, TAG_KEY = 42, TAG_ECHO = 54, TAG_VHT_RATES = 102 };
enum { PEER_WIDTH = 4 };			/* parameter of CMD_PEER_PARAM: 0-2: 20, 40, 80 MHz */
enum { VERSION = 0x01000000, ABI = 312 };
static uint8_t *out, *start;
static uint8_t mac[6] = { 0x00, 0x03, 0x7f, 0x50, 0x00, 0x01 };

static void begin(uint32_t event) { start = out = htc_room(); put32(out, event); out += 4; }
static void u32(uint32_t v) { put32(out, v); out += 4; }
static void part(uint32_t tag, uint32_t len) { u32(len | tag << 16); }
static void finish(void) { htc_send(EP_WMI, out - start); }
static void zeros(uint32_t n) { while (n--) u32(0); }
static void abi(void) { u32(VERSION); u32(ABI); u32(0x5f414351); u32(0x4c4d); u32(0); u32(0); }	/* "QCA_ML" */

/* Whose rules apply, from the data of the board: 0x8000 and the number of a country (ISO 3166), here 826. Without one the driver takes those of the USA, and channels 12 and 13 are gone */
static uint32_t region(void)
{
	enum { BOARD = 0x40a2e0, REGION = 12 };
	const uint8_t *board = (const uint8_t *)get(BOARD);
	return board ? get16(board + REGION) : 0;
}
void wmi_ready(void)
{
	enum { OTHER_ADDRESS = 155 - 128 };
	begin(EV_SERVICES_TOO);				/* services from 128 on: searching with another address */
	part(TAG_SERVICES_TOO, 20);
	u32(128); u32(1u << OTHER_ADDRESS); zeros(3);
	finish();
	begin(EV_SERVICE_READY);
	part(TAG_SERVICE_READY, 128);
	u32(0x7b);					/* build */
	abi();
	u32(3);						/* bands: 2.4 and 5 GHz */
	u32(10); u32(1);				/* fragments of a packet, antennas */
	u32(0x85b); u32(0x339011b2); u32(0xfffe);	/* HT, VHT and its rates */
	u32(63); u32(63);				/* power, steps of 0.5 dB */
	u32(0); u32(0);
	u32(512);					/* longest beacon */
	u32(0); u32(68); u32(1);			/* memory of the host, channels in a scan, board */
	zeros(32 - 21);
	part(TAG_REG_CAPS, 36);
	u32(region()); u32(63); u32(7); u32(0xbc0); u32(0x1ff80d); u32(2312); u32(2732); u32(4920); u32(6100);	/* from ... to, MHz: outside of it the driver switches the channels off */
	part(TAG_ARRAY_U32, 128);			/* services, four bits in each word */
	u32(1); zeros(2); u32(1 << (13 - 12)); u32(1 << (16 - 16) | 1 << (17 - 16) | 1 << (18 - 16)); zeros(4); u32(1 << (36 - 36)); zeros(22);	/* 0: we send the beacons, 13: the host may sleep, 16: answers for its addresses, 17: searching by ourselves, 18: new keys, 36: direct links (TDLS) */
	part(TAG_ARRAY_STRUCT, 0);
	finish();
}
static void ready(void)
{
	begin(EV_READY);
	part(TAG_READY, 40);
	abi();
	u32(get32(mac)); u32(get16(mac + 4));
	zeros(2);
	finish();
}
void wmi_scan_event(uint32_t event, uint32_t reason, uint32_t mhz, uint32_t request, uint32_t id, uint32_t vdev)
{
	begin(EV_SCAN);
	part(TAG_SCAN_EVENT, 24);
	u32(event); u32(reason); u32(mhz); u32(request); u32(id); u32(vdev);
	finish();
}
void wmi_management(const uint8_t *frame, uint32_t len, uint32_t channel, uint32_t snr)
{
	enum { HEAD = 40, NO_SIGNAL = 0x80 };
	if (len > HTC_ROOM - 100) return;
	begin(EV_MANAGEMENT);
	part(TAG_MANAGEMENT, HEAD);
	u32(channel); u32(snr); u32(channel > 14 ? 60 : 10); u32(channel > 14 ? 0 : 1); u32(len); u32(0);	/* rate in 0.1 Mbit/s, mode, status */
	u32(snr); u32(NO_SIGNAL); u32(NO_SIGNAL); u32(NO_SIGNAL);
	part(TAG_ARRAY_BYTES, (len + 3) & ~3u);
	for (uint32_t i = 0; i < len; i += 4) u32(get32(frame + i));
	finish();
}
/* The host counts these when the access point is about to change its channel, and changes it when the countdown in the beacons is over */
void wmi_beacon_sent(uint32_t vdev)
{
	begin(EV_BEACON_SENT);
	part(TAG_BEACON_SENT, 8);
	u32(vdev); u32(0);
	finish();
}
/* a pulse that may be one of a radar; the two words are the summary of the hardware */
void wmi_pulse(uint32_t time, uint32_t strength, uint32_t mhz, uint32_t word0, uint32_t word1)
{
	enum { HEAD = 40, SUMMARY = 12, RADAR_PULSE = 5 };
	begin(EV_PULSE);
	part(TAG_PULSES, 16);
	u32(1); u32(time); u32(0); u32(HEAD + SUMMARY);
	part(TAG_ARRAY_BYTES, HEAD + SUMMARY);
	u32(time); u32(mhz); u32(strength | 20 << 8 | RADAR_PULSE << 16);
	u32(strength); u32(0x80); u32(0x80); u32(0x80); zeros(2); u32(SUMMARY);
	u32(8 | 0xf8 << 16 | 0xbbu << 24); u32(word0); u32(word1);
	finish();
}
/* no beacons of the access point any more */
void wmi_lost(uint32_t vdev)
{
	begin(EV_ROAM);
	part(TAG_ROAM, 12);
	u32(vdev); u32(NO_BEACONS); u32(0);
	finish();
}
/* the partner of a direct link does not answer any more: back to the way through the access point */
void wmi_partner_lost(uint32_t vdev, const uint8_t *mac)
{
	begin(EV_PARTNER);
	part(TAG_PARTNER, 20);
	u32(mac[0] | mac[1] << 8 | mac[2] << 16 | (uint32_t)mac[3] << 24); u32(mac[4] | mac[5] << 8);
	u32(1); u32(0); u32(vdev);				/* should be ended, because of sending */
	finish();
}
/* a search of ours has found one of the names */
void wmi_found(uint32_t vdev)
{
	begin(EV_FOUND);
	part(TAG_FOUND, 4);
	u32(vdev);
	finish();
}
/* a station does not answer any more */
void wmi_gone(const uint8_t *mac)
{
	begin(EV_GONE);
	part(TAG_GONE, 8);
	u32(get32(mac)); u32(get16(mac + 4));
	finish();
}
/* the busy time of a channel, in cycles of a clock with 88 MHz; the driver takes the difference between begin and end */
void wmi_channel_info(uint32_t mhz, uint32_t end, int32_t noise, uint32_t busy, uint32_t cycles)
{
	begin(EV_CHANNEL_INFO);
	part(TAG_CHANNEL_INFO, 52);
	u32(0); u32(mhz); u32(end); u32(noise); u32(busy); u32(cycles); zeros(6); u32(88);
	finish();
}
/* the next part behind p (its head): contents and length if it has this kind */
static const uint8_t *next(const uint8_t **p, const uint8_t *end, uint32_t tag, uint32_t *len)
{
	const uint8_t *at = *p + 4 + get16(*p);
	*len = 0;
	if (at + 4 > end || at + 4 + get16(at) > end) return 0;
	*p = at;
	if (get16(at + 2) != tag) return 0;
	*len = get16(at);
	return at + 4;
}
/* 0 number, request, vdev, priority, events; 20 dwell time active, passive, 28 rest at least, at most; 56 flags; 64 channels, addresses, 72 names, 76 bytes of elements; 84 address, 92 mask; then the parts */
static void start_scan(const uint8_t *p, const uint8_t *end)
{
	const uint8_t *c = p + 4, *list, *names, *elements;
	uint32_t n, all_names, addresses, bytes;
	struct scan_order o;
	if (get16(p + 2) != TAG_START_SCAN || get16(p) < 100 || !(list = next(&p, end, TAG_ARRAY_U32, &n))) return;
	names = next(&p, end, TAG_ARRAY_FIXED, &all_names); next(&p, end, TAG_ARRAY_FIXED, &addresses); elements = next(&p, end, TAG_ARRAY_BYTES, &bytes);
	o.id = get32(c); o.request = get32(c + 4); o.vdev = get32(c + 8); o.active = get32(c + 20); o.passive = get32(c + 24); o.rest = get32(c + 28); o.most_rest = get32(c + 32);
	o.flags = get32(c + 56); o.names = all_names / 36; o.elements = get32(c + 76) < bytes ? get32(c + 76) : bytes; o.channels = 0;
	for (uint32_t i = 0; i < 6; i++) { o.mac[i] = c[84 + i]; o.mask[i] = c[92 + i]; }
	scan_start(&o, list, n / 4, names, elements);
}
/* what may be done on each channel, see start_vdev */
static void channels(const uint8_t *p, const uint8_t *end)
{
	uint32_t n, i = 0;
	const uint8_t *c = next(&p, end, TAG_ARRAY_STRUCT, &n);
	if (c && n >= 28) radio_slower = get32(c + 16) >> 15 & 1 ? 2 : get32(c + 16) >> 14 & 1;		/* the driver marks all or none: 14 half, 15 a quarter */
	if (c) for (const uint8_t *last = c + n; c + 28 <= last; c += 28) if (get16(c + 2) == TAG_CHANNEL) scan_law(i++, get32(c + 4), get32(c + 16), c[4 + 18] / 2, c[4 + 20]);
}
static void answer(uint32_t event, uint32_t tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	begin(event);
	part(tag, 16);
	u32(a); u32(b); u32(c); u32(d);
	finish();
}
/* the host's addresses: flags, vdev, number of more IPv6 ones; then two of IPv6 (flags, address twice, ...), two of IPv4, more of IPv6, each with a head */
static void addresses(const uint8_t *p, const uint8_t *end)
{
	wake_no_addresses(get32(p + 8));
	for (uint32_t i = 0; i < 3; i++) {
		uint32_t n;
		const uint8_t *a = next(&p, end, TAG_ARRAY_STRUCT, &n);
		if (!a) return;
		for (const uint8_t *last = a + n; a + 12 <= last && a + 4 + get16(a) <= last; a += 4 + get16(a)) if (a[4] & 1) wake_address(i == 1 ? 4 : 6, a + 8);
	}
}
/* searching again and again: flags, vdev, cycles with the short period, time per channel active, passive, (requests at once, rest 2x, factor,) short and long period, names, channels, delay; address, mask; then the names and the channels */
static void seek(const uint8_t *p, const uint8_t *end)
{
	const uint8_t *c = p + 4, *list, *channels;
	uint32_t n, all;
	struct seek_order o = { get32(c + 4), get32(c), get32(c + 12), get32(c + 16), get32(c + 36), get32(c + 40), get32(c + 8), get32(c + 52), get32(c + 44), get32(c + 48) };
	if (!(o.flags & SEEK_BEGINS)) { seek_stop(); return; }
	if (!(list = next(&p, end, TAG_ARRAY_STRUCT, &all)) || !(channels = next(&p, end, TAG_ARRAY_U32, &n))) return;
	if (o.names > all / 76) o.names = all / 76;
	if (o.channels > n / 4) o.channels = n / 4;
	seek_start(&o, list, channels, c + 56, c + 64);
}
enum { RADAR = 1 << 10 };
/* vdev, number of the request, beacon interval, DTIM, flags, name (length, 32 bytes), ...; then the channel: MHz, middle (2x), flags, power (lowest, highest, by law: half dBm), antenna gain by law (dB) */
static void start_vdev(uint8_t *c, uint8_t *end, uint32_t again)
{
	uint8_t *ch = c + get16(c - 4) + 4;
	uint32_t failed = 1;
	/* an access point on a channel with radar only starts after the host has listened for a minute, and we go on listening: radar_pulse() */
	if (ch + 24 <= end) { vdev_radar(get32(c), !!(get32(ch + 12) & RADAR)); failed = vdev_start(get32(c), get32(ch), get32(ch + 4), ch[12] & 0x3f, ch[18] / 2, ch[20]); }
	if (!failed && vdev_is_ap(get32(c))) ap_network(get32(c), get32(c + 8), get32(c + 12), get32(c + 16), c + 24, get32(c + 20));
	answer(EV_STARTED, TAG_STARTED, get32(c), get32(c + 4), again, failed);
}
/* vdev, address (8 bytes), number, flags (1: for all), kind, counters (56 bytes), length, ...; then the key */
static void install_key(uint8_t *c, uint8_t *end)
{
	uint8_t *key = c + get16(c - 4) + 4;
	uint32_t failed = 1;
	if (key <= end && get32(c + 80) <= (uint32_t)(end - key)) failed = peer_key(get32(c), c + 4, get32(c + 12), get32(c + 16) & 1, get32(c + 20), key, get32(c + 80), get32(c + 24) | (uint64_t)get32(c + 28) << 32);
	begin(EV_KEY);
	part(TAG_KEY, 24);
	u32(get32(c)); u32(get32(c + 4)); u32(get32(c + 8)); u32(get32(c + 12)); u32(get32(c + 16)); u32(failed);
	finish();
}
/* so many bytes of the first part are read below; a shorter message is not for us */
static uint32_t needs(uint32_t cmd)
{
	switch (cmd) {
	case CMD_START_SCAN: return 100;
	case CMD_VDEV_CREATE: case CMD_PEER_PARAM: case CMD_SERVICE: return 20;
	case CMD_SEEK: return 72;
	case CMD_VDEV_START: case CMD_VDEV_RESTART: return 56;
	case CMD_VDEV_UP: return 16;
	case CMD_ACCESS: return 116;
	case CMD_KEY: return 84;
	case CMD_VDEV_PARAM: case CMD_BEACON: case CMD_POWER_PARAM: case CMD_PEER_CREATE: case CMD_PEER_DELETE: case CMD_WAKE_PATTERN: case CMD_WAKE_EVENTS: return 12;
	case CMD_PEER_ASSOC: return 24;
	case CMD_ANSWER: case CMD_POWER_MODE: case CMD_ADDRESSES: return 8;
	case CMD_KEYS: return 48;
	case CMD_VDEV_DELETE: case CMD_VDEV_STOP: case CMD_VDEV_DOWN: case CMD_ECHO: case CMD_HANG: return 4;
	}
	return 0;
}
void wmi_receive(uint8_t *m, uint32_t len)
{
	uint32_t cmd = get32(m) & 0xffffff;
	uint8_t *c = m + 8, *end = m + len;			/* contents of the first part */
	if (len < 8 || len - 8 < needs(cmd)) { note('w' << 8 | '!', cmd, len); return; }
	note('w' << 8 | 'm', cmd, len);
	switch (cmd) {
	case CMD_INIT: ready(); break;
	case CMD_START_SCAN: start_scan(m + 4, end); break;
	case CMD_STOP_SCAN: scan_stop(); break;
	case CMD_VDEV_CREATE: vdev_create(get32(c), get32(c + 4), c + 12); break;
	case CMD_SEEK: seek(m + 4, end); break;
	case CMD_VDEV_DELETE: seek_stop(); vdev_delete(get32(c)); break;
	case CMD_VDEV_START: case CMD_VDEV_RESTART: scan_stop(); start_vdev(c, end, cmd == CMD_VDEV_RESTART); break;
	case CMD_CHANNELS: channels(m + 4, end); break;
	case CMD_VDEV_STOP: scan_stop(); vdev_stop(get32(c)); answer(EV_STOPPED, TAG_STOPPED, get32(c), 0, 0, 0); break;
	case CMD_VDEV_UP: vdev_up(get32(c), get32(c + 4), c + 8); break;
	case CMD_ACCESS: for (uint32_t i = 0; i < 4; i++) {		/* per class: -, least, most, pause, longest, two flags */
		const uint8_t *a = c + 4 + 28 * i;
		struct access x = { .least = get32(a + 4) & 1023, .most = get32(a + 8) & 1023, .pause = get32(a + 12) & 0xff, .longest = get32(a + 16) };
		if (end - c >= 4 + 4 * 28) vdev_access(get32(c), i, &x);
	} break;
	case CMD_VDEV_DOWN: vdev_down(get32(c)); break;
	case CMD_KEY: install_key(c, end); break;
	case CMD_VDEV_PARAM: { uint32_t what = get32(c + 4); if (what == LISTEN) power_every(get32(c + 8)); if (what == VDEV_SLOW || what == VDEV_ALL || what == VDEV_GROUP) vdev_rate(get32(c), what, get32(c + 8)); break; }
	case CMD_BEACON: case CMD_ANSWER: {				/* vdev, (where the TIM element is,) length; an empty part; the frame */
		const uint8_t *p = m + 4, *f;
		uint32_t n, tim = cmd == CMD_BEACON ? get32(c + 4) : 0, bytes = get32(c + (cmd == CMD_BEACON ? 8 : 4));
		next(&p, end, TAG_ARRAY_BYTES, &n);
		if (!n) { f = next(&p, end, TAG_ARRAY_BYTES, &n); } else f = p + 4;
		if (!f || bytes > n) break;
		if (cmd == CMD_BEACON) ap_beacon(get32(c), f, bytes, tim); else ap_answer(get32(c), f, bytes);
		break;
	}
	case CMD_HANG: if (get32(c) == STAND_STILL) for (;;) ; rest_crash(get32(c)); break;		/* to test what the host does then */
	case CMD_POWER_MODE: power_mode(get32(c + 4)); break;
	case CMD_POWER_PARAM: if (get32(c + 4) == INACTIVE) power_inactive(get32(c + 8)); if (get32(c + 4) == TRIGGERS) power_service(get32(c + 8)); break;
	case CMD_SERVICE: peer_service(get32(c), c + 4, get32(c + 12), get32(c + 16)); break;
	case CMD_PEER_CREATE: peer_create(get32(c), c + 4); break;
	case CMD_PEER_DELETE: peer_delete(get32(c), c + 4); break;
	case CMD_PEER_PARAM: if (get32(c + 12) == PEER_WIDTH) peer_width(c + 4, get32(c + 16)); break;
	case CMD_PEER_ASSOC: {
		uint32_t most = 7;					/* two bits for each stream: up to MCS7, 8, 9, 3: none */
		for (uint8_t *t = m + 4; t + 4 <= end; t += 4 + get16(t)) if (get16(t + 2) == TAG_VHT_RATES && t + 12 <= end) most = 7 + (get32(t + 8) & 3);
		peer_assoc(get32(c + 8), c, get32(c + 16), get32(c + 20), most > 9 ? 7 : most); break;
	}
	case CMD_WAKE_PATTERN: if (get32(c + 8) == ROUTER_PATTERN) wake_router_every(get32(end - 4)); break;		/* that of bytes is always the one for our own address */
	case CMD_WAKE_EVENTS: wake_events(get32(c), get32(c + 4), get32(c + 8)); break;
	case CMD_ADDRESSES: addresses(m + 4, end); break;
	case CMD_KEYS: {
		uint32_t what = get32(c + 4), renewed;
		uint64_t replay;
		if (what & KEYS_ON) wake_keys(get32(c), c + 8, c + 24, get32(c + 40) | (uint64_t)get32(c + 44) << 32);
		if (what & KEYS_STATUS) {
			wake_status(&renewed, &replay);
			begin(EV_NEW_KEY); part(TAG_NEW_KEY, 20);
			u32(get32(c)); u32(0); u32(renewed); u32(replay); u32(replay >> 32);
			finish();
		}
		if (what & KEYS_OFF) wake_keys(get32(c), 0, 0, 0);
		break;
	}
	case CMD_SLEEP: scan_stop(); wake_sleep(); break;
	case CMD_AWAKE: wake_here(); answer(EV_WOKEN, TAG_WOKEN, 0, 0, wake_reason(), 0); break;
	case CMD_SUSPEND: scan_stop(); station_leave(); htc_suspended(); break;
	case CMD_ECHO: answer(EV_ECHO, TAG_ECHO, get32(c), 0, 0, 0); break;
	}
}
