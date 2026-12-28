/* SPDX-License-Identifier: MIT */
/* HTT, the host's protocol for data packets */
#include "fw.h"
#include "copy.h"
#include "station.h"
enum { H2T_VERSION = 0, H2T_FRAME = 1, T2H_VERSION = 0, T2H_FRAME = 1, T2H_PEER = 3, T2H_NO_PEER = 4, T2H_SENT = HTT_SENT, T2H_SECRET = 0x0b, T2H_CREDITS = 0x0f, REPORT = HTT_REPORT };
enum { FRAME_HEAD = 16, NOT_ENCRYPTED = 1 << 2, NO_TID = 1 << 7, CHECKSUM = 1 << 14, WANTS_REPORT = 1 << 15 };
/* a station gets a number, with which the host knows it from now on; or loses it */
void htt_peer(uint32_t number, uint32_t vdev, const uint8_t *mac, uint32_t on)
{
	uint8_t *m = htc_room();
	put32(m, on ? T2H_PEER | vdev << 8 | number << 16 : T2H_NO_PEER | number << 16);
	if (on) { put32(m + 4, get32(mac)); put32(m + 8, get16(mac + 4)); }
	htc_send(EP_HTT, on ? 12 : 4);
}
/* a received data frame: type, 16: no traffic class, number of the station; one range; strength; ...; description of 20 bytes, one whole frame; one good one */
static uint32_t plcp[3];					/* as in the message: bits 24-31 of the first word, then two of 24 bits */
void htt_rate(const uint32_t *s)
{
	enum { SLOW_KIND = 1 << 4, VALID = 1 << 7 };			/* 802.11b; the start of the packet was seen */
	plcp[0] = VALID | (s[0] & 0xf) << 1 | (s[0] & SLOW_KIND ? 1 << 5 : 0); plcp[1] = (s[0] & 0xff000000) | (s[1] & 0xffffff); plcp[2] = s[2] & 0xffffff;
}
void htt_deliver(uint32_t peer, const uint8_t *frame, uint32_t len, uint32_t strength, uint32_t tid, uint64_t number)
{
	enum { HEAD = 56, DESCRIPTION = 20 };
	uint8_t *m;
	if (len > HTC_ROOM - 100) return;
	m = htc_room();
	rom_memset(m, 0, HEAD + DESCRIPTION);
	put32(m, T2H_FRAME | (number ? tid : 16) << 8 | peer << 16);
	put32(m + 4, 1 << 24);
	m[8] = strength; m[11] = plcp[0]; put32(m + 36, plcp[1]); put32(m + 40, plcp[2]);
	put16(m + 44, 4);
	put32(m + 48, DESCRIPTION << 16 | 3u << 24);
	put32(m + 52, 1 | 1 << 8);
	if (number) { put32(m + HEAD, 1 << 12); put32(m + HEAD + 4, number); put32(m + HEAD + 8, number >> 32); }
	m += HEAD + DESCRIPTION;
	copy_words(m, frame, len);
	htc_send(EP_HTT, HEAD + DESCRIPTION + len);
}
/*
 * Every packet of 1500 bytes costs 1792 on the way to the host, because messages have whole blocks of 256, and the bus is what limits the speed. Two of them in one A-MSDU cost 3328, and Linux takes that apart on
 * its own. So long packets become one with a single part here; mbox_run() puts two of them together. The policy "no acknowledgement" keeps Linux from sorting: it would miss the number of the second one.
 * With the packet number, as always: Linux checks that nobody sends an old one again, and without it, it would throw the parts away, because only frames that say "encrypted" may have some.
 */
void htt_deliver_direct(uint32_t peer, const uint8_t *f, uint32_t len, uint32_t strength, uint64_t number)
{
	enum { HEAD = 76, HEADER = 26, PART = 14, LONG = 1000, NO_ANSWER = 1 << 5, SEVERAL = 1 << 7, FROM_AP = 2 };
	uint8_t *m;
	uint32_t data = len - HEADER, several = data > LONG && !(f[24] & SEVERAL) && len <= HTC_ROOM - 100 - PART;		/* it may be one already */
	if (len > HTC_ROOM - 100) return;
	m = htc_room();
	rom_memset(m, 0, HEAD);
	put32(m, T2H_FRAME | peer << 16);
	put32(m + 4, 1 << 24);
	m[8] = strength; m[11] = plcp[0]; put32(m + 36, plcp[1]); put32(m + 40, plcp[2]);
	put16(m + 44, 4);
	put32(m + 48, 20 << 16 | 3u << 24);
	put32(m + 52, 1 | 1 << 8);
	put32(m + 56, 1 << 12); put32(m + NUMBER_AT - 8, number); put32(m + NUMBER_AT - 4, number >> 32);
	m += HEAD;
	for (uint32_t i = 0; i < HEADER; i++) m[i] = f[i];
	m[24] = (m[24] & ~(3 << 5)) | NO_ANSWER | (several ? SEVERAL : 0);
	m += HEADER;
	if (several) {
		const uint8_t *to = f + (f[1] & FROM_AP ? 4 : 16), *from = f + (f[1] & FROM_AP ? 16 : 10);
		for (uint32_t i = 0; i < 6; i++) { m[i] = to[i]; m[6 + i] = from[i]; }
		m[12] = data >> 8; m[13] = data;
		m += PART;
		mbox_joinable(peer, PART + data);
	}
	if (several) copy_words(m, f + HEADER, data);
	else { m[0] = f[HEADER]; m[1] = f[HEADER + 1]; if (data > 2) copy_words(m + 2, f + HEADER + 2, data - 2); }		/* it begins in the middle of a word */
	htc_send(EP_HTT, HEAD + HEADER + (several ? PART : 0) + data);
}
/* "I have everything up to this number": what a station sends when it gives up a frame. For Linux, which has not seen the numbers of the direct ones */
void htt_position(uint32_t peer, const uint8_t *f, uint32_t next)
{
	enum { HEAD = 76 };
	uint8_t *m = htc_room();
	rom_memset(m, 0, HEAD + 20);
	put32(m, T2H_FRAME | 16 << 8 | peer << 16);
	put32(m + 4, 1 << 24);
	m[8] = 1; put16(m + 44, 4);
	put32(m + 48, 20 << 16 | 3u << 24);
	put32(m + 52, 1 | 1 << 8);
	m += HEAD;
	m[0] = 0x84;
	for (uint32_t i = 0; i < 12; i++) m[4 + i] = f[4 + i];
	m[16] = 4;					/* compressed, traffic class 0 */
	put16(m + 18, next << 4);
	htc_send(EP_HTT, HEAD + 20);
}
/*
 * The host may only send as many messages as it has credits. Each one stands for a place in the queue of station.c, so its messages never block the way to us (the driver would report an
 * overflow after a tenth of a second and the frame be lost). A place is free again when its frame is done. Only for the frames of logging in and out the host wants to know what became of
 * them: result 0: acknowledged, 1: thrown away, 2: no answer.
 * Never more than AT_ONCE for the host: the driver puts up to 32 messages, 1792 bytes each, into one transfer, which has to end where the mailbox ends. But mailbox 1 has only 36 KB: a
 * longer one begins in the space of mailbox 0 and all its frames end up there. Mailbox 0 has 56 KB, enough for all 32. There it may have more: it begins a new transfer after 32, and with only 32
 * credits it stood still while they came back (measured with UDP: 7800 frames a second instead of 9000).
 */
#define AT_ONCE (mbox_frames ? 36u * 1024 / HTC_ROOM : STATION_ROOM - 4)
static uint32_t back;						/* places that are free and not promised to the host */
struct { uint32_t given, came, frames, thrown, messages; } htt_counts;
void htt_sent(uint32_t id, uint32_t result)
{
	back++;
	htt_report(id, result);
}
void htt_report(uint32_t id, uint32_t result)
{
	if (!(id & REPORT)) return;
	uint8_t *m = htc_room();
	put32(m, T2H_SENT | (NO_TID | result) << 8 | 1 << 16);
	put32(m + 4, id & 0xffff);
	htc_send(EP_HTT, 8);
}
static void credits(uint32_t n)
{
	uint8_t *m = htc_room();
	put32(m, T2H_CREDITS | n << 16);
	htt_counts.given += n; htt_counts.messages++;
	htc_send(EP_HTT, 4);
}
void htt_run(void)
{
	uint32_t has = htt_counts.given - htt_counts.came, n = has < AT_ONCE ? AT_ONCE - has : 0;
	if (n > back) n = back;
	/* each message costs the host an interrupt and slow registers: few large ones, but never let it run dry */
	if (!n || !mbox_free() || (n < AT_ONCE / 2 && has > AT_ONCE / 4) || (n < AT_ONCE / 3 && !mbox_idle())) return;
	back -= n;
	credits(n);
}
void htt_ready(void) { back = STATION_ROOM; }
static uint32_t send(uint8_t *m, uint32_t len, uint32_t number)
{
	uint32_t flags = get16(m + 2), n = get16(m + 4), id = get16(m + 6) | (flags & WANTS_REPORT ? REPORT : 0);
	enum { KIND_OF_FRAME = 5, ETHERNET = 2 };			/* 0: raw, from a monitor interface; 2: for the partner of a direct link */
	uint32_t result;
	uint8_t *f = m + FRAME_HEAD, how = m[1];			/* station_direct() writes over it */
	if (n + FRAME_HEAD > len) len = 0;
	if (len && how >> KIND_OF_FRAME == ETHERNET && !(f = station_direct(flags & 0x3f, f, &n))) len = 0;
	if (len && scan_send(flags & 0x3f, f, n, &result)) { htt_sent(id, result); return 0; }
	if (len && !(how >> KIND_OF_FRAME)) { if (!station_raw(flags & 0x3f, f, n, id, number)) return 1; }
	else if (len && !station_send(flags & 0x3f, f, n, flags >> 6 & 0x1f, how & NOT_ENCRYPTED, flags & CHECKSUM, id, number)) return 1;
	htt_counts.thrown++;
	htt_sent(id, 1);
	return 0;
}
uint32_t htt_receive(uint8_t *m, uint32_t len, uint32_t number)
{
	note('t' << 8 | 'x', get32(m), len);
	htt_counts.came++;
	if (m[0] == H2T_FRAME) { htt_counts.frames++; return send(m, len, number); }
	back++;
	if (m[0] == H2T_VERSION) {
		uint8_t *a = htc_room();
		put32(a, T2H_VERSION | 32 << 8 | 3 << 16);
		htc_send(EP_HTT, 4);
	}
	return 0;
}
/* The station uses CCMP now (0: nothing). With this the driver gives the packet numbers from htt_deliver() to mac80211, which checks them after sorting the frames. */
void htt_secret(uint32_t peer, uint32_t on)
{
	uint8_t *m = htc_room();
	rom_memset(m, 0, 28);
	put32(m, T2H_SECRET | (0x80 | (on ? 6 : 0)) << 8 | peer << 16);
	htc_send(EP_HTT, 28);
}
