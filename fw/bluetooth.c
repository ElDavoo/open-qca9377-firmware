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
enum { COMMAND = 0xf000, COMMAND2 = 0xf008, RESET_TX = 1, RESET_RX = 2, TX_CONTROL = 0xf010, CLOCK_DIV = 3, NO_AMPLIFIER_UPDATE = 4, ATTRIBUTES = 0xf014, SCHEDULE = 0xf018,
	MESSAGES = 0xf020, MESSAGES_LEN = 0xf024, EVENTS = 0xf028, EVENTS_ON = 0xf02c, EVENT_SENT = 1 << 0, PAYLOAD = 0xf098, PRIORITY = 0xf04c, PRIORITY_LAST = 0xf05c,
	HEARD = 0xf038, HEARD_ON = 0xf03c, HEARD_AMPLIFIER = 1 << 9, HEARD_WAKING = 1 << 11, SHARE = 0xf0ac, SHARE_MCI = 1 << 2, SHARE_2G = 1 << 9, SHARE_5G = 1 << 19, SHARE2 = 0xf148, MISC = 0xf274, MAC_MISC = 0x18120, NO_RECEIVE_IF_BT = 1 << 20, LINE = 0xb18, LINE_WAKE = 1, LINE_AWAKE = 1 << 3, LINE_ON = 0x26 };
enum { LNA_TAKE = 0x98, LNA_TRANS = 0x9c, REQ_WAKE = 0xc0, SYS_WAKING = 0x70, REMOTE_RESET = 0xff, NO_TIME = 1 << 13 };
static uint32_t messages[32 * 4] __attribute__((aligned(16))), schedule[64] __attribute__((aligned(16)));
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
enum { TELL_VERSION = 0, TELL_STATUS = 2, TELL_HALT = 3, TELL_FLAGS = 7, FLAGS_RULES = 0x40e };
static uint32_t tell(uint32_t what, uint32_t bytes, uint32_t last)
{
	put(EVENTS, EVENT_SENT);
	put(PAYLOAD, 0); put(PAYLOAD + 4, 12 | what << 8 | bytes << 16); put(PAYLOAD + 8, bytes >> 16 | last << 16); put(PAYLOAD + 12, 0);
	put(COMMAND, 0x80 | 16 << 8);
	return wait_for(EVENTS, EVENT_SENT, 500);
}
uint32_t bluetooth_flags(uint32_t band) { return tell(TELL_FLAGS, FLAGS_RULES, band ? 2 : 1); }	/* 1: set, 2: clear */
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
	static const uint32_t weights[4] = { 0x02027d02, 0x03020202, 0x02020202, 0x02030202 };	/* of our kinds of frames against Bluetooth's; 0: we never get a turn */
	for (uint32_t i = 0; i < 4; i++) put(0xf0b0 + 4 * i, weights[i]);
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
	change(LINE, 0, LINE_ON);
	for (uint32_t i = 0; i < 10 && !(get(LINE) & LINE_AWAKE); i++) rom_delay(10);
	if (!(get(LINE) & LINE_AWAKE)) {
		change(LINE, LINE_WAKE, 0); rom_delay(10); change(LINE, 0, LINE_WAKE); rom_delay(10); change(LINE, LINE_WAKE, 0);
		for (uint32_t i = 0; i < 500 && !(get(LINE) & LINE_AWAKE); i++) rom_delay(10);
	}
	if (get(LINE) & LINE_AWAKE) result |= BT_LINE;
	/* clean the line, wake the other side up, take the preamplifier */
	if (say(REMOTE_RESET, 0, 16, ~0u, ~0u)) result |= BT_SENT;
	rom_delay(5);
	say(REQ_WAKE, NO_TIME, 0, 0, 0);
	if (wait_for(HEARD, HEARD_WAKING, 2000)) result |= BT_AWAKE;
	say(SYS_WAKING, NO_TIME, 0, 0, 0);
	rom_delay(10);
	if (band) say(LNA_TAKE, NO_TIME, 1, 0x70000000, 0);		/* not needed on 5 GHz: Bluetooth may have it */
	else {								/* it becomes ours */
		say(LNA_TRANS, 0, 1, 0, 0);
		if (wait_for(HEARD, HEARD_AMPLIFIER, 1000)) result |= BT_AMPLIFIER;
	}
	tell(TELL_VERSION, 0, 0); tell(TELL_HALT, 0, 0); tell(TELL_STATUS, 1, 0); bluetooth_flags(band);
	change(TX_CONTROL, 0, NO_AMPLIFIER_UPDATE);
	put(0xf2a4, 0x10a05); put(0xf270, 0xc0003);
	return result | get(HEARD) << 8;
}
