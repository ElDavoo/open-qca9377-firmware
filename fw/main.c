/* SPDX-License-Identifier: MIT */
/* Start and main loop. The ROM calls start() after loading; we never return, so its event system does not run. */
#include <stddef.h>
#include "bluetooth.h"
#include "fw.h"
#include "radio.h"
#include "station.h"
#include "ap.h"
#include "wake.h"
enum { CLOCK = 0x1054, AWAKE = 500 };	/* the processor rests after so many microseconds without anything to do */
void rom_pool(uint32_t, uint32_t, uint32_t);
const uint32_t *radio_values[2];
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
	enum { EVERY = 2000000 };
	static uint32_t last;
	if (!station_home() || scan_away() || get(CLOCK) - last < EVERY) return;
	last = get(CLOCK);
	radio_temperature();
}
/* the compiler uses them for structs and arrays */
void *memset(void *to, int v, size_t n) { rom_memset(to, v, n); return to; }
void *memcpy(void *to, const void *from, size_t n) { uint8_t *t = to; const uint8_t *f = from; while (n--) *t++ = *f++; return to; }
void rom_memory(uint32_t);
extern char bss_start[], bss_end[], text_end[];
__attribute__((section(".text.start"))) void start(void)
{
	irq_off();
	rom_memory((uint32_t)text_end);
	rom_memset(bss_start, 0, bss_end - bss_start);
	notes.magic = 0x600dc0de;
	rom_pool(0x46c000, 0x2c000, 0);		/* up to the end of the memory, 0x498000: that is what there is if the program ends before 0x9f0000 */
	__asm__ volatile("mov %0, a1" : "=a"(notes.stack));
	notes.radio = radio_init();
	/* asks the driver to count credits for data frames; it looks here when it connects (hi_acs_flags in ath10k's targaddrs.h) */
	put(0x4008c0, get(0x4008c0) | 1 << 17);
	mbox_init();
	rest_start();
	htc_ready();
	for (uint32_t last = get(CLOCK);;) {
		if (!station_quiet() || !mbox_quiet() || !mbox_idle() || scan_on()) last = get(CLOCK);
		uint32_t quiet = get(CLOCK) - last, most = quiet || scan_on() ? power_run() : 0;
		uint32_t ap = ap_wait();
		uint32_t call = wake_run(), search = seek_run();
		if (most > ap) most = ap;
		if (most > call) most = call;
		if (most > search) most = search;
		if (most && quiet > AWAKE) rest(most < LONGEST_REST ? most : LONGEST_REST);
		rest_watch();
		monitor_run();
		mbox_run();
		htt_run();
		scan_run();
		bluetooth_run();
		ap_run();
		if (!scan_away()) { station_run(); if (station_home()) radio_adapt(); }
		temperature();
		for (uint32_t box = 0; box < 4; box++) {
			uint32_t len, number;
			uint8_t *m = mbox_get(box, &len, &number);
			if (!m) continue;
			note('r' << 8 | box, get32(m), len);
			wake_here();
			if (!htc_receive(m, len, number)) mbox_done(box, number);
		}
	}
}
