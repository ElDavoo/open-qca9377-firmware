/* SPDX-License-Identifier: ISC */
/*
 * Copyright (c) 2008-2011 Atheros Communications Inc. (order of the steps, from ar9003_mci.c of the Linux driver ath9k)
 *
 * Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN
 * CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */
/*
 * Bluetooth sits on the same chip and shares antenna and preamplifier with us. Both sides exchange short messages through a unit that ath9k calls MCI
 * (there at 0x1800, here at 0xf000). While it is off, the preamplifier belongs to Bluetooth and Wi-Fi only hears something by chance.
 */
#include "bluetooth.h"
void rom_delay(uint32_t);
struct { uint32_t shares, result, heard, again, woken, asked, measured, silence; } bluetooth_counts;	/* silence: the longest, us */
enum { COMMAND = 0xf000, COMMAND2 = 0xf008, RESET_TX = 1, RESET_RX = 2, TX_CONTROL = 0xf010, CLOCK_DIV = 3, NO_AMPLIFIER_UPDATE = 4, ATTRIBUTES = 0xf014, SCHEDULE = 0xf018,
	MESSAGES = 0xf020, MESSAGES_LEN = 0xf024, EVENTS = 0xf028, EVENTS_ON = 0xf02c, EVENT_SENT = 1 << 0, PAYLOAD = 0xf098, PRIORITY = 0xf04c, PRIORITY_LAST = 0xf05c,
	HEARD = 0xf038, HEARD_ON = 0xf03c, HEARD_AMPLIFIER = 1 << 9, HEARD_WAKING = 1 << 11, SHARE = 0xf0ac, SHARE_MCI = 1 << 2, SHARE_2G = 1 << 9, SHARE_5G = 1 << 19, SHARE2 = 0xf148, MISC = 0xf274, MAC_MISC = 0x18120, NO_RECEIVE_IF_BT = 1 << 20, LINE = 0xb18, LINE_WAKE = 1, LINE_AWAKE = 1 << 3, LINE_ON = 0x26 };
enum { LNA_TAKE = 0x98, LNA_TRANS = 0x9c, REMOTE_RESET = 0xff, NO_TIME = 1 << 13 };
/*
 * Who goes first. The unit compares a number for what we send (0xf0b0-0xf0bf, one byte for each kind) with the priority of Bluetooth's packet. The vendor always lets Bluetooth go first, also with the
 * empty packets that keep a connection: then nearly nothing is left for Wi-Fi. No fixed number is right: with 4 instead of 2 Bluetooth can keep a connection but hardly begin one, because it does
 * that with the same priority. So the time is divided while Bluetooth is active. It gets its part back only when nothing of ours is on the air; ours begins also for a frame that is waiting already,
 * or it could wait for ever.
 *
 * A connection that begins gets all the time, and one of which Bluetooth says that it is urgent (that comes up to half a second late). Two devices that have found each other have 20 ms to agree. If
 * that is disturbed, ours thinks it is connected and the other one does not, and it calls for 20 seconds, so often and so loudly that nothing else gets through. While it is looking for somebody it
 * does not tell us about its packets; the first ones we hear of are those of the new connection.
 */
enum { AGENT = 12, PROFILE = 5, STATUS = 6, HELP_FOR = 9000000, BEGINS_FOR = 3000000 };
#ifdef EXPERIMENT
#define FIXED
#else
#define FIXED static const
#endif
FIXED uint32_t bluetooth_weights[2][4] = { { 0x02027d02, 0x03020202, 0x02020202, 0x02030202 }, { 0x01017d01, 0x3b3b3b01, 0x3b3b3b01, 0x3b3b3b3b } };
FIXED uint32_t bluetooth_parts[2] = { 40000, 20000 };				/* microseconds: the whole, of it ours */
struct { uint32_t urgent, links, ours, changes, since; } bluetooth_state;		/* urgent, links: one bit for each number that Bluetooth gives */
static uint32_t messages[32 * 4] __attribute__((aligned(16))), schedule[64] __attribute__((aligned(16)));
enum { WHO_WAITS = 0x18170, QUEUES = 0xf << 13, FROM_QUEUE_5 = 5 << 13 };		/* ath9k: AR_BT_COEX_MODE, from this queue on frames are important */
static void change(uint32_t reg, uint32_t clear, uint32_t set) { put(reg, (get(reg) & ~clear) | set); }
static uint32_t wait_for(uint32_t reg, uint32_t bits, uint32_t us)
{
	for (; us >= 10; us -= 10) { if (get(reg) & bits) { put(reg, bits); return 1; } rom_delay(10); }
	return 0;
}
static uint32_t say(uint32_t what, uint32_t flags, uint32_t length, uint32_t first, uint32_t rest)
{
	put(EVENTS, EVENT_SENT);
	for (uint32_t i = 0; i < (length + 3) / 4; i++) put(PAYLOAD + 4 * i, i == 3 ? rest & ~0xffu : i ? rest : first);
	put(COMMAND, what | length << 8 | flags);
	return wait_for(EVENTS, EVENT_SENT, 500);
}
/* a longer message: type 12 (sharing), what, up to 5 bytes */
enum { HEARD_PACKETS = 1 << 3 | 1 << 4 | 1 << 5, HEARD_RESET = 1, HEARD_MESSAGE = 1 << 8, REPORTS_WITHIN = 10000 };
enum { TELL_VERSION = 0, TELL_STATUS = 2, TELL_HALT = 3, TELL_FLAGS = 7, FLAGS_RULES = 0x40e };
static uint32_t tell(uint32_t what, uint32_t bytes, uint32_t last)
{
	put(EVENTS, EVENT_SENT);
	put(PAYLOAD, 0); put(PAYLOAD + 4, 12 | what << 8 | bytes << 16); put(PAYLOAD + 8, bytes >> 16 | last << 16); put(PAYLOAD + 12, 0);
	put(COMMAND, 0x80 | 16 << 8);
	return wait_for(EVENTS, EVENT_SENT, 500);
}
uint32_t bluetooth_flags(uint32_t band) { return tell(TELL_FLAGS, FLAGS_RULES, band ? 2 : 1); }	/* 1: set, 2: clear */
/* the order matters: Bluetooth may just be waking up, and gives the preamplifier away only after it has reported */
static uint32_t hello(uint32_t band)
{
	uint32_t waited = 0;
	tell(TELL_HALT, 0, 0); tell(TELL_VERSION, 0, 0); tell(TELL_STATUS, 1, 0);
	for (; !(get(HEARD) & (HEARD_RESET | HEARD_MESSAGE)) && waited < REPORTS_WITHIN; waited += 10) rom_delay(10);
	bluetooth_flags(band);
	put(HEARD, HEARD_AMPLIFIER);
	if (band) say(LNA_TAKE, NO_TIME, 1, 0x70000000, 0);		/* not needed on 5 GHz: Bluetooth may have it */
	else say(LNA_TRANS, 0, 1, 0, 0);				/* it becomes ours */
	tell(TELL_STATUS, 1, 0);
	return waited < REPORTS_WITHIN;
}
uint32_t bluetooth_share(uint32_t band)
{
	uint32_t result = 0;
	for (uint32_t i = 0; i < 128; i++) messages[i] = ~0u;		/* marks an empty place */
	for (uint32_t i = 0; i < 64; i++) schedule[i] = 0;
	put(MESSAGES, (uint32_t)messages); change(MESSAGES_LEN, 0xffff, 32); put(SCHEDULE, (uint32_t)schedule);
	/* who gets what: preamplifier shared, one antenna; the values of the vendor */
	put(0xf260, 3); change(0xf264, ~0x20fff014u, 0x20100014);
	change(SHARE, 0x7000 | 2 | SHARE_2G | SHARE_5G | SHARE_MCI, 0x1d69 | (band ? SHARE_5G : SHARE_2G));
	put(SHARE2, 0x12080003);
	for (uint32_t i = 0; i < 4; i++) put(0xf0b0 + 4 * i, bluetooth_weights[0][i]);
	change(TX_CONTROL, 0, CLOCK_DIV); change(0xf00c, 0, 4); change(MISC, 0, 1);
	for (uint32_t i = 0; i < 4; i++) put(PRIORITY + 4 * i, ~0u);
	put(PRIORITY_LAST, 0xffff);
	change(SHARE, 0, SHARE_MCI);
	change(COMMAND2, 0, RESET_TX); rom_delay(1); change(COMMAND2, RESET_TX, 0);
	change(COMMAND2, 0, RESET_RX); rom_delay(1); change(COMMAND2, RESET_RX, 0);
	put(ATTRIBUTES, 0xe8010000);
	change(TX_CONTROL, NO_AMPLIFIER_UPDATE, 0);
	put(EVENTS_ON, 0); put(HEARD_ON, 0); put(HEARD, get(HEARD)); put(EVENTS, get(EVENTS));
	/* its processor may be asleep: a pulse wakes it */
	change(0x180fc, 1 << 17, 0);
	change(MAC_MISC, NO_RECEIVE_IF_BT, 1 << 28 | 1 << 10);		/* or the MAC does not receive while Bluetooth has the antenna */
	change(WHO_WAITS, QUEUES, FROM_QUEUE_5);
	change(0xf268, 0x7c0000, 0x40000); put(0xf290, 0x2ee0); put(0xf294, 0x13601); put(0xf26c, get(0xf26c));
	change(LINE, 0, LINE_ON);
	for (uint32_t i = 0; i < 10 && !(get(LINE) & LINE_AWAKE); i++) rom_delay(10);
	if (!(get(LINE) & LINE_AWAKE)) {
		change(LINE, LINE_WAKE, 0); rom_delay(10); change(LINE, 0, LINE_WAKE); rom_delay(10); change(LINE, LINE_WAKE, 0);
		for (uint32_t i = 0; i < 500 && !(get(LINE) & LINE_AWAKE); i++) rom_delay(10);
	}
	if (get(LINE) & LINE_AWAKE) result |= BT_LINE;
	/*
	 * Clean the line, say hello, take the preamplifier. ath9k also asks whether the other side is awake (0xc0) and says that we are (0x70); the vendor's firmware for this chip does not, and
	 * Bluetooth's processor hangs after it if it runs already.
	 */
	if (say(REMOTE_RESET, 0, 16, ~0u, ~0u)) result |= BT_SENT;
	rom_delay(750);
	if (hello(band)) result |= BT_AWAKE;
	if (!band && wait_for(HEARD, HEARD_AMPLIFIER, 1000)) result |= BT_AMPLIFIER;
	change(TX_CONTROL, 0, NO_AMPLIFIER_UPDATE);
	/* 0xf270 says which events of 0xf26c interrupt. We ask instead; one that nobody clears would keep the whole chip awake for ever (bit 14 of 0x844) */
	put(0xf2a4, 0x10a05); put(0xf270, 0); put(0xf26c, get(0xf26c));
	return result | get(HEARD) << 8;
}
/*
 * While the firmware runs. Bluetooth starts when the host wants it, also later than we, and wakes up again and again; each time it says so, and then the preamplifier has to be asked for again.
 */
enum { WAKE_ASKED = 1 << 12, SOMEBODY = 1 | HEARD_WAKING | WAKE_ASKED, WAKE_SEEN = 1 << 10, CLOCK = 0x1054, OFTEN = 1000 };
#ifdef EXPERIMENT
uint32_t bluetooth_off;
#endif
static uint32_t band_now = ~0u, last;
void bluetooth_band(uint32_t band)
{
	uint32_t before = band_now;
#ifdef EXPERIMENT
	if (bluetooth_off) return;
#endif
	if (before != ~0u) { change(MAC_MISC, NO_RECEIVE_IF_BT, 0); change(WHO_WAITS, QUEUES, FROM_QUEUE_5); }	/* setting the channel changed it */
	if (band == before) return;
	band_now = band;
	if (before == ~0u) { bluetooth_counts.result = bluetooth_share(band); bluetooth_counts.shares++; last = get(CLOCK); return; }
	change(SHARE, SHARE_2G | SHARE_5G, band ? SHARE_5G : SHARE_2G);
	if (band) say(LNA_TAKE, NO_TIME, 1, 0x70000000, 0); else say(LNA_TRANS, 0, 1, 0, 0);
	bluetooth_flags(band);
}
#ifdef EXPERIMENT
struct { uint32_t count, w[64][5]; } bluetooth_log;		/* time and message; also kinds of short messages when they change (second word ~0) */
static void log_it(const uint32_t *m, uint32_t kinds)
{
	uint32_t *w = bluetooth_log.w[bluetooth_log.count++ % 64];
	w[0] = get(CLOCK); for (uint32_t i = 0; i < 4; i++) w[1 + i] = m ? m[i] : i ? kinds : ~0u;
}
#endif
static void set(uint32_t *bits, uint32_t bit, uint32_t on) { *bits = on ? *bits | 1u << (bit & 31) : *bits & ~(1u << (bit & 31)); }
/*
 * Bluetooth was on the air a moment ago. It hits some of our frames then, however fast they are. Who takes that for a bad connection and goes on slower needs more time for each frame, is hit more
 * often, and ends with nothing arriving on either side.
 */
static uint32_t spoke, spoke_once, began;
uint32_t bluetooth_active(void) { return !band_now && spoke_once && get(CLOCK) - spoke < 100000; }
void bluetooth_divide(uint32_t waiting)
{
	if (bluetooth_state.urgent && get(CLOCK) - bluetooth_state.since > HELP_FOR) bluetooth_state.urgent = 0;		/* it does not always say that it is over */
	uint32_t ours = bluetooth_active() && get(CLOCK) - began > BEGINS_FOR && !bluetooth_state.urgent && get(CLOCK) % bluetooth_parts[0] < bluetooth_parts[1];
	if (band_now || ours == bluetooth_state.ours || (waiting && !ours)) return;
	bluetooth_state.ours = ours; bluetooth_state.changes++;
	for (uint32_t i = 0; i < 4; i++) put(0xf0b0 + 4 * i, bluetooth_weights[ours][i]);
}
/*
 * Bluetooth wants to measure its part of the radio and asks for silence. Without an answer it asks again every 30 ms, and its processor hangs in the end. ath9k: agree, then wait for up to 25 ms
 * for the report that it is done.
 */
enum { ASKS_TO_MEASURE = 0, HAS_MEASURED = 2, AGREED = 4, SILENCE = 25000, OURS_OUT = 6000 };
enum { SENDING = 0x10840, BEACONS = 1 << 9, BASEBAND = 0x1a20c };
static void listen_to(void);
static uint32_t measured, asked;
static void agree(void)
{
	uint32_t from = get(CLOCK);
	while (get(SENDING) & 0x3ff & ~BEACONS && get(CLOCK) - from < OURS_OUT) ;	/* what is on the air has to end */
	put(BASEBAND, 0);
	put(EVENTS, EVENT_SENT);
	put(PAYLOAD, 0); put(PAYLOAD + 4, AGREED); put(PAYLOAD + 8, 0); put(PAYLOAD + 12, 0);
	put(COMMAND, 0x80 | 16 << 8);
	wait_for(EVENTS, EVENT_SENT, 500);
	for (from = get(CLOCK), measured = 0; !measured && get(CLOCK) - from < SILENCE; ) listen_to();
	bluetooth_counts.asked++; bluetooth_counts.measured += measured; from = get(CLOCK) - from;
	if (from > bluetooth_counts.silence) bluetooth_counts.silence = from;
	put(BASEBAND, 1);
}
static void understand(const uint8_t *m)			/* the names of the fields are those of ath9k */
{
	if (m[4] == ASKS_TO_MEASURE) asked = 1;
	if (m[4] == HAS_MEASURED) measured = 1;
	if (m[4] != AGENT) return;
	if (m[5] == STATUS) { set(&bluetooth_state.urgent, m[7] + (m[6] ? 16 : 0), m[8]); if (m[8]) bluetooth_state.since = get(CLOCK); }
	if (m[5] == PROFILE) set(&bluetooth_state.links, m[7], m[8]);
}
static uint32_t at;
static void listen_to(void)
{
	uint32_t up_to = get(MESSAGES_LEN) >> 16;
	if (up_to >= 32) return;						/* nothing yet */
	while (at != (up_to + 1) % 32) {
#ifdef EXPERIMENT
		if ((messages[4 * at + 1] & 0xffff) != 0x0b0c) log_it(messages + 4 * at, 0);		/* twice a second, not known */
#endif
		understand((const uint8_t *)(messages + 4 * at));
		at = (at + 1) % 32;
	}
}
void bluetooth_run(void)
{
	uint32_t heard;
#ifdef EXPERIMENT
	static uint32_t kinds;
	if (band_now != ~0u && (heard = get(HEARD)) != kinds) { kinds = heard; log_it(0, heard); }
#endif
	if (band_now != ~0u && (heard = get(HEARD)) != ~0u && heard & HEARD_PACKETS) {
		put(HEARD, heard & HEARD_PACKETS);
		if (!bluetooth_active()) began = get(CLOCK);
		spoke = get(CLOCK); spoke_once = 1;
	}
	if (band_now != ~0u) { listen_to(); if (asked) { asked = 0; agree(); } }
	if (band_now == ~0u || (heard = get(HEARD)) == ~0u || !(heard & SOMEBODY) || get(CLOCK) - last < OFTEN) return;		/* all ones: the unit rests */
	last = get(CLOCK);
	put(HEARD, heard); bluetooth_counts.heard |= heard;
	if (heard & WAKE_ASKED) { change(COMMAND2, 0, WAKE_SEEN); rom_delay(1); change(COMMAND2, WAKE_SEEN, 0); bluetooth_counts.woken++; }
	bluetooth_counts.again++;
	hello(band_now);
}
