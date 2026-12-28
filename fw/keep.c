/* SPDX-License-Identifier: MIT */
/*
 * MAC and radio without power while the chip sleeps. They lose their registers then, baseband and keys do not. Which registers have to be saved is a list that comes out of the closed firmware
 * (scripts/tables.py): some must not be read, some start something. See "Resting and sleeping" in HARDWARE.md.
 */
#include "fw.h"
#include "radio.h"
#include "receive.h"
#include "tables.h"
enum { MODE = 0x90c, KEEPS = 1 << 7, LOSES = 3 << 12 | 1, SUPPLY = 0x914, SUPPLY_BITS = 7, BASEBAND = 0x1a20c, RUN = 1, KICK = 2, HOLD = 0x1a354, HOLD_NOW = 1 << 18, HOLD_ASLEEP = 1 << 26 };
enum { RADIO_START = 0x7400, RADIO_ON = 1 << 5, LOCK = 0x5110, LOCKING = 1, LOCK_WAY = 0x510c, RINGS = 0x10300, RINGS_OFF = 3 << 8, RINGS_SIZE = 0x10384 };
enum { SEEN = 0x18400, SEEN_END = 0x18600, DIAG = 0x18048, DIAG_QUIET = 1 << 5 | 1 << 25 };
enum { MAC, FILTERS, STARTS, RADIO };			/* the lists: ordinary ones, those that let frames in, those that start with bit 31 (0x102e0...), the analogue part */
static uint32_t kept[KEPT_MOST], diag, saved;
uint32_t keep_none;					/* 1: for measuring, they keep their power */
struct { uint32_t saved, restored, late; } keep_counts;
static void change(uint32_t reg, uint32_t clear, uint32_t set) { put(reg, (get(reg) & ~clear) | set); }
/* only when it changes */
static void mode(uint32_t bits) { uint32_t is = get(MODE), be = (is & ~(LOSES | KEEPS)) | bits; if (is != be) put(MODE, be); }
static void wait(uint32_t us) { for (uint32_t t = cycles(); cycles() - t < us * 200;) ; }		/* the clock with microseconds stands still while the radio sleeps */
static void save(void)
{
	uint32_t *to = kept;
	for (const struct kept *k = kept_registers; k->count; k++) for (uint32_t i = 0; i < k->count; i++) *to++ = get(k->from + 4 * i);
}
static void restore(uint32_t lists)
{
	const uint32_t *v = kept;
	for (const struct kept *k = kept_registers; k->count; v += k->count, k++) {
		if (!(lists >> k->list & 1)) continue;
		for (uint32_t i = 0; i < k->count; i++) {
			uint32_t a = k->from + 4 * i;
			put(a, a >> 4 == 0x102e ? v[i] | 1u << 31 : a == RADIO_START ? v[i] & ~RADIO_ON : v[i]);
		}
	}
}
/* May the chip sleep? Before the radio was set up for the first time its registers cannot be saved, and without a list of them neither */
uint32_t keep_ready(void) { return radio_used && (keep_none || kept_registers[0].count); }
/* before the radio sleeps. Result 0: not now, a frame is coming in */
uint32_t keep_save(void)
{
	if (!keep_ready()) return 1;			/* nothing saved, so nothing may lose its power: as the ROM has it */
	if (keep_none) { mode(KEEPS); return 1; }
	diag = get(DIAG);
	put(DIAG, diag | DIAG_QUIET);
	wait(10);
	if (receive_waiting()) { put(DIAG, diag); return 0; }
	change(HOLD, 0, HOLD_NOW);
	change(BASEBAND, RUN, 0);
	save();
	radio_sleeps();
	change(HOLD, 0, HOLD_ASLEEP);
	change(BASEBAND, 0, RUN);
	change(HOLD, HOLD_NOW, 0);
	mode(LOSES | KEEPS);
	keep_counts.saved++; saved = 1;
	return 1;
}
/* the chip is waking up; the radio still sleeps */
void keep_restore(void)
{
	if (!saved) return;
	change(SUPPLY, SUPPLY_BITS, 0);
	wait(5);
	restore(1 << MAC | 1 << STARTS);
	/* the MAC fills this memory itself and the closed firmware does not save it. After power on there is anything in it */
	for (uint32_t a = SEEN; a < SEEN_END; a += 4) put(a, 0);
	restore(1 << RADIO);
	change(RADIO_START, 0, RADIO_ON);
	change(HOLD, HOLD_ASLEEP, 0);
	change(BASEBAND, 0, KICK); change(BASEBAND, KICK, 0);
	change(SUPPLY, SUPPLY_BITS, 1);
	wait(5);
	restore(1 << FILTERS);
	change(LOCK_WAY, 0xf, 8);
	change(RINGS, RINGS_OFF, 0); put(RINGS_SIZE, 0x32000);
	for (uint32_t n = 0; get(LOCK) & LOCKING; n++) if (n >= 100) { keep_counts.late++; break; }
	keep_counts.restored++;
}
/* the radio is awake again. If the chip did not sleep the baseband is still on hold */
void keep_on(void)
{
	if (!saved) return;
	saved = 0;
	if (get(HOLD) & HOLD_ASLEEP) { change(HOLD, HOLD_ASLEEP, 0); change(BASEBAND, 0, KICK); change(BASEBAND, KICK, 0); }
	radio_awake();
	put(DIAG, diag);
}
