/* SPDX-License-Identifier: MIT */
/* Start and main loop. The ROM calls start() after loading; we never return, so its event system does not run. */
#include "fw.h"
#include "radio.h"
#include "station.h"
void rom_pool(uint32_t, uint32_t, uint32_t);
extern const uint32_t values_2g[];
const uint32_t *radio_values[2] = { values_2g, 0 };		/* registers that differ from the ROM's values; 5 GHz: still those of the ROM */
struct { uint32_t magic, count, last[64][4], radio, stack, pool; } notes ALIGNED;
void note(uint32_t what, uint32_t a, uint32_t b)
{
	uint32_t *n = notes.last[notes.count % 64];
	n[0] = what; n[1] = a; n[2] = b; n[3] = cycles();
	notes.count++;
}
/* the transmit power follows the temperature */
static void temperature(void)
{
	enum { CLOCK = 0x1054, EVERY = 2000000 };
	static uint32_t last;
	if (!station_home() || scan_on() || get(CLOCK) - last < EVERY) return;
	last = get(CLOCK);
	radio_temperature();
}
void rom_memory(uint32_t);
extern char bss_start[], bss_end[], text_end[];
__attribute__((section(".text.start"))) void start(void)
{
	irq_off();
	rom_memory((uint32_t)text_end);
	rom_memset(bss_start, 0, bss_end - bss_start);
	notes.magic = 0x600dc0de;
	rom_pool(0x458000, 0x40000, 0);		/* up to the end of the memory, 0x498000: that is what there is if the program ends before 0x9f0000 */
	__asm__ volatile("mov %0, a1" : "=a"(notes.stack));
	notes.radio = radio_init();
	/* asks the driver to count credits for data frames; it looks here when it connects (hi_acs_flags in ath10k's targaddrs.h) */
	put(0x4008c0, get(0x4008c0) | 1 << 17);
	mbox_init();
	htc_ready();
	for (;;) {
		monitor_run();
		mbox_run();
		htt_run();
		scan_run();
		if (!scan_on()) { station_run(); if (station_home()) radio_adapt(); }
		temperature();
		for (uint32_t box = 0; box < 4; box++) {
			uint32_t len, number;
			uint8_t *m = mbox_get(box, &len, &number);
			if (!m) continue;
			note('r' << 8 | box, get32(m), len);
			if (!htc_receive(m, len, number)) mbox_done(box, number);
		}
	}
}
