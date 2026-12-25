/* SPDX-License-Identifier: MIT */
/* Loads the settings of the radio at every change of the channel, in the order of the ROM. What comes later in the ROM's reset builds on them, so they must not be written afterwards. */
#include "fw.h"
#include "radio.h"
#include "tables.h"
#include "hw.h"
#ifndef OLD_ON_2G
#define OLD_ON_2G (1 << 6 | 1 << 10)
#endif
enum { CLOCK_CONTROL = 0x1034, WIDTH = 0x1a204, MODE = 0x1a208, FILTERS = 1 << 10, ANALOGUE = 0x6014, ANALOGUE_LOADED = 0xcc008711, BOARD = 0x40a2e0, TYPES_5G = 0xe7, TYPES_2G = 0x167 };
uint32_t tables_rom;
/* the ROM's own list and what its loader puts into the places for the gains (boards of type 1) */
enum { LIST = 0x413640, PLACES = 50 };
static const struct { uint32_t head, row; } rom_gain[6] = { { 0x01000001, 0x955690 }, { 0, 0 }, { 0x000f0001, 0x9566d0 }, { 0x00610001, 0x956990 }, { 0x00020201, 0x956690 }, { 0x00030201, 0x9568d0 } };
static void load(uint32_t place, uint32_t kind, uint32_t rows, const uint32_t *row, uint32_t high, uint32_t wide, uint32_t how)
{
	uint32_t columns = kind == TABLE_PLAIN ? 1 : kind == TABLE_BANDS ? 2 : 5, column = kind == TABLE_PLAIN ? 1 : kind == TABLE_BANDS ? 1 + high : high ? 3 + wide : 1 + !!wide;
	if (!(how & (kind == TABLE_PLAIN ? 0xffff : kind == TABLE_BANDS ? 0x2ffff : 0x6ffff))) return;
	if (place == 5 && get(ANALOGUE) == ANALOGUE_LOADED) return;		/* once is enough, it keeps them over a reset */
	if ((place == 17 || place == 19) && get(MODE) & FILTERS) return;	/* two sets of filters */
	if ((place == 18 || place == 20) && !(get(MODE) & FILTERS)) return;
	for (uint32_t i = 0; i < rows; i++) put(row[i * (columns + 1)], row[i * (columns + 1) + column]);
}
void tables_load(const struct channel *c, uint32_t how)
{
	uint32_t high = c->freq > 3000, wide = c->mode == 10 || c->mode == 13 ? 2 : c->mode == 6 || c->mode == 7 || c->mode == 9 || c->mode == 12;
	uint32_t types = ((const uint8_t *)REG(BOARD))[high ? TYPES_5G : TYPES_2G], receiver = (types & 7) == 1, transmitter = types >> 4 & 1;
	/*
	 * 2.4 GHz: the receiver gets stuck at once if the newer gain table is there while the ROM sets up the channel, or with the newer limits. So first the ROM's, then tables_gain(). The
	 * preamplifier is shared with Bluetooth on this band, probably it needs something that we do not do yet
	 */
	uint32_t old = tables_rom | (high ? 0 : OLD_ON_2G);
	put(CLOCK_CONTROL, 0x303);
	put(WIDTH, (get(WIDTH) & ~3u) | 1);
	for (uint32_t place = 0; place < PLACES; place++) {
		if (old >> (place & 31) & 1) {
			uint32_t gain = place - 6 < 6, head = gain ? rom_gain[place - 6].head : REG(LIST + 8 * place), row = gain ? rom_gain[place - 6].row : REG(LIST + 8 * place + 4);
			if (head & 1) load(place, head >> 8 & 0xff, head >> 16, (const uint32_t *)row, high, wide, how);
			continue;
		}
		for (const struct table *t = tables; t->rows; t++)
			if (t->place == place && (t->type == ANY_TYPE || t->type == (place == 6 || place == 10 ? receiver : transmitter))) load(place, t->kind, t->rows, t->row, high, wide, how);
	}
	if (high) {
		uint32_t mhz = c->middle < 4800 ? 4800 : c->middle > 6000 ? 6000 : c->middle, at = 1 + (mhz - 4775) / 50;
		for (uint32_t i = 0; i < CHANNEL_REGISTERS; i++) put(channel_values[i][0], channel_values[i][at]);
		put(channel_gain[transmitter][0], channel_gain[transmitter][at]);
	}
	put(CLOCK_CONTROL, 0x304);
	put(0x183d4, get(0x183d4) | 1 << 30);
	put(WIDTH, (get(WIDTH) & ~3u) | wide);
}
/* 2.4 GHz, after the channel has been set up */
void tables_gain(void)
{
	uint32_t receiver = (((const uint8_t *)REG(BOARD))[TYPES_2G] & 7) == 1;
	for (const struct table *t = tables; t->rows; t++) if (t->place == 6 && t->type == receiver) load(6, t->kind, t->rows, t->row, 0, 0, ~0u);
}
