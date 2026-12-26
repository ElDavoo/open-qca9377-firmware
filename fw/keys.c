/* SPDX-License-Identifier: MIT */
/* The table of keys for receiving, see keys.h. An entry is at the place that the hardware computes from address and key number, or up to SKIP places behind it if others are there. */
#include "fw.h"
#include "keys.h"
enum { PLACES = 128, SKIP = 16, TABLE = 0x1867c, TABLE_PLACES = 0x18680, TABLE_SKIP = 0x18684, TABLE_HOW = 0x18688 };
enum { VALID = 1u << 31, GROUP = 1 << 18, NUMBER = 16 };
struct entry { uint32_t low, high, record; };			/* address 4 + 2 bytes, key number << 16 | group | valid */
struct entry key_table[PLACES + SKIP] __attribute__((aligned(2048)));	/* none across a multiple of 4 KB, see struct desc in hw.h */
static uint32_t place(uint32_t high, uint32_t number, uint32_t group)
{
	uint32_t v = high << 9 | number << 5 | group << 4;
	v = (v & 0xffff) + (v >> 16);
	return (v ^ v >> 8) & (PLACES - 1);
}
void keys_start(void)
{
	put(TABLE, (uint32_t)key_table); put(TABLE_PLACES, PLACES); put(TABLE_SKIP, SKIP); put(TABLE_HOW, 0x600000);
}
void keys_set(const uint8_t *mac, uint32_t number, uint32_t group, const struct tx_record *record)
{
	uint32_t low = mac[0] | mac[1] << 8 | mac[2] << 16 | (uint32_t)mac[3] << 24, high = mac[4] | mac[5] << 8, what = high | number << NUMBER | (group ? GROUP : 0);
	struct entry *at = &key_table[place(high, number, !!group)], *e, *free = 0;
	for (e = at; e < at + SKIP; e++) {
		if (e->high & VALID && e->low == low && (e->high & ~VALID) == what) { free = e; break; }
		if (!(e->high & VALID) && !free) free = e;
	}
	if (!free) return;						/* full: these frames are decrypted by the processor */
	free->high = 0; barrier();					/* the hardware may look at any time */
	if (!record) return;
	free->low = low; free->record = (uint32_t)record; barrier();
	free->high = what | VALID; barrier();
}
const struct tx_record *keys_used(uint32_t place) { return place < PLACES + SKIP && key_table[place].high & VALID ? (const struct tx_record *)key_table[place].record : 0; }
