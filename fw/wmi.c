/* SPDX-License-Identifier: MIT */
/* WMI, commands of the host and our events: u32 number, then tagged parts: u16 length, u16 tag, contents */
#include "fw.h"
#include "station.h"
enum { EV_SERVICE_READY = 1, EV_READY = 2, EV_SCAN = 0x3001, EV_STARTED = 0x5001, EV_STOPPED = 0x5002, EV_KEY = 0x5003, EV_MANAGEMENT = 0x7001, EV_ECHO = 0x1d001 };
enum { CMD_INIT = 1, CMD_START_SCAN = 0x3001, CMD_STOP_SCAN = 0x3002, CMD_VDEV_CREATE = 0x5001, CMD_VDEV_DELETE, CMD_VDEV_START, CMD_VDEV_RESTART, CMD_VDEV_UP, CMD_VDEV_STOP,
	CMD_VDEV_DOWN, CMD_VDEV_PARAM, CMD_KEY, CMD_PEER_CREATE = 0x6001, CMD_PEER_DELETE, CMD_PEER_PARAM = 0x6004, CMD_PEER_ASSOC, CMD_SUSPEND = 0x11001, CMD_ECHO = 0x1d001 };
enum { TAG_ARRAY_U32 = 16, TAG_ARRAY_BYTES = 17, TAG_ARRAY_STRUCT = 18, TAG_SERVICE_READY = 32, TAG_REG_CAPS = 33, TAG_READY = 35, TAG_SCAN_EVENT = 36,
	TAG_MANAGEMENT = 44, TAG_START_SCAN = 77, TAG_STARTED = 40, TAG_STOPPED = 41, TAG_KEY = 42, TAG_ECHO = 54, TAG_VHT_RATES = 102 };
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

void wmi_ready(void)
{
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
	u32(0); u32(0x210024); u32(0x833a); u32(63); u32(7); u32(2312); u32(2732); u32(4920); u32(6100);	/* from ... to, MHz: outside of it the driver switches the channels off */
	part(TAG_ARRAY_U32, 128);			/* services, four bits in each word */
	zeros(32);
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
/* number, request, vdev, priority, events, dwell time active, passive, ... ; then the parts with channels, names, addresses, elements */
static void start_scan(uint8_t *p, uint8_t *end)
{
	uint8_t *c = p + 4, *list = c + get16(p);
	if (get16(p + 2) != TAG_START_SCAN || list + 4 > end || get16(list + 2) != TAG_ARRAY_U32 || list + 4 + get16(list) > end) return;
	scan_start(get32(c), get32(c + 4), get32(c + 8), get32(c + 24), list + 4, get16(list) / 4);
}
static void answer(uint32_t event, uint32_t tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	begin(event);
	part(tag, 16);
	u32(a); u32(b); u32(c); u32(d);
	finish();
}
/* vdev, number of the request, beacon interval, ...; then the channel: MHz, middle (2x), flags, power (lowest, highest, by law: half dBm), antenna gain by law (dB) */
static void start_vdev(uint8_t *c, uint8_t *end, uint32_t again)
{
	uint8_t *ch = c + get16(c - 4) + 4;
	uint32_t failed = 1;
	if (ch + 24 <= end) failed = vdev_start(get32(c), get32(ch), get32(ch + 4), ch[12] & 0x3f, ch[18] / 2, ch[20]);
	answer(EV_STARTED, TAG_STARTED, get32(c), get32(c + 4), again, failed);
}
/* vdev, address (8 bytes), number, flags (1: for all), kind, counters (56 bytes), length, ...; then the key */
static void install_key(uint8_t *c, uint8_t *end)
{
	uint8_t *key = c + get16(c - 4) + 4;
	uint32_t failed = 1;
	if (key + get32(c + 80) <= end) failed = peer_key(get32(c), c + 4, get32(c + 12), get32(c + 16) & 1, get32(c + 20), key, get32(c + 80), get32(c + 24) | (uint64_t)get32(c + 28) << 32);
	begin(EV_KEY);
	part(TAG_KEY, 24);
	u32(get32(c)); u32(get32(c + 4)); u32(get32(c + 8)); u32(get32(c + 12)); u32(get32(c + 16)); u32(failed);
	finish();
}
void wmi_receive(uint8_t *m, uint32_t len)
{
	uint32_t cmd = get32(m) & 0xffffff;
	uint8_t *c = m + 8, *end = m + len;			/* contents of the first part */
	note('w' << 8 | 'm', cmd, len);
	switch (cmd) {
	case CMD_INIT: ready(); break;
	case CMD_START_SCAN: start_scan(m + 4, end); break;
	case CMD_STOP_SCAN: scan_stop(); break;
	case CMD_VDEV_CREATE: vdev_create(get32(c), get32(c + 4), c + 12); break;
	case CMD_VDEV_DELETE: vdev_delete(get32(c)); break;
	case CMD_VDEV_START: case CMD_VDEV_RESTART: scan_stop(); start_vdev(c, end, cmd == CMD_VDEV_RESTART); break;
	case CMD_VDEV_STOP: vdev_stop(get32(c)); answer(EV_STOPPED, TAG_STOPPED, get32(c), 0, 0, 0); break;
	case CMD_VDEV_UP: vdev_up(get32(c), get32(c + 4), c + 8); break;
	case CMD_VDEV_DOWN: vdev_down(get32(c)); break;
	case CMD_KEY: install_key(c, end); break;
	case CMD_PEER_CREATE: peer_create(get32(c), c + 4); break;
	case CMD_PEER_DELETE: peer_delete(get32(c), c + 4); break;
	case CMD_PEER_PARAM: if (get32(c + 12) == PEER_WIDTH) peer_width(c + 4, get32(c + 16)); break;
	case CMD_PEER_ASSOC: {
		uint32_t most = 7;					/* two bits for each stream: up to MCS7, 8, 9, 3: none */
		for (uint8_t *t = m + 4; t + 4 <= end; t += 4 + get16(t)) if (get16(t + 2) == TAG_VHT_RATES && t + 12 <= end) most = 7 + (get32(t + 8) & 3);
		peer_assoc(get32(c + 8), c, get32(c + 20), most > 9 ? 7 : most); break;
	}
	case CMD_SUSPEND: scan_stop(); station_leave(); htc_suspended(); break;
	case CMD_ECHO: answer(EV_ECHO, TAG_ECHO, get32(c), 0, 0, 0); break;
	}
}
