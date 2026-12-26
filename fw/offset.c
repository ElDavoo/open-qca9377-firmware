/* SPDX-License-Identifier: MIT */
/*
 * The offset of the receiver. Its amplifiers and mixers add a constant voltage to the signal, more at high gain, and different on every channel. To the unit that looks for frames that is a very
 * regular signal: without a correction it "finds" 30000 of them per second and calls the channel busy two thirds of the time (5180-5320 MHz and from 5700 on). Two converters, one for I and
 * one for Q, can add a voltage of their own, 0-255, 128 is about nothing. The hardware takes their values from tables, by the gain it uses at that moment:
 *   0x300, 32 values: first amplifier (8 steps) and mixer (4); 0x380, 16 values: what is added for the second amplifier (4 steps) and the third (4); 0x3c0, 4 values: written by the hardware itself.
 * They are found like this, with the baseband standing still:
 *   1. The hardware measures seven values on its own with the antenna's amplifier off. They tell what the later amplifiers contribute, on every channel the same.
 *   2. A meter shows the voltage. At the highest gain of the first amplifier and the mixer the right value of the converters is looked for. What it is more than in 1. comes from the first two
 *      and depends on the channel. At lower gain it is less, by the ratios below.
 */
#include "radio.h"
enum { BASEBAND = 0x1a20c, WIDTH = 0x1a204, LEVEL_CONTROL = 0x1a2c4, RUN = 1, OFFSET = 1 << 11, FILTER = 1 << 16, PEAK = 1 << 20, GAIN_WAY = 0x19e6c, TABLES_USED = 0x19fc8, RESULTS = 0x19fa0,
	TABLE_AT = 0x1a7f0, TABLE_DATA = 0x1a7f4, CLOCK = 0x1054, RESET = 0x1000 };
enum { AMPLIFIER_2G = 0x6000, AMPLIFIER_5G = 0x6200, AMPLIFIERS_ON = 0x6288, FRONT = 0x615c, MIXER = 0x6160, LATER = 0x6164, FILTERS = 0x6280, FILTERS_MODE = 0x6284, METER = 0x6380, METER_START = 0xc12200, METER_RUNS = 1 << 13,
	METER_I = 0x63d0, METER_Q = 0x63d4, CONVERTER_A = 0x63ac, CONVERTER_B = 0x63bc, CONVERTER_WAY = 0x63c4, CONVERTERS = 0x63cc };
void rom_delay(uint32_t);
struct { uint32_t ok, us, failed; uint8_t found[2], measured[7][2]; int32_t slope[2]; } radio_offset;
static uint32_t old;
static void change(uint32_t reg, uint32_t clear, uint32_t set) { put(reg, (get(reg) & ~clear) | set); }
static uint32_t wait_clear(uint32_t reg, uint32_t bits, uint32_t us)
{
	for (uint32_t from = get(CLOCK); get(reg) & bits;) if (get(CLOCK) - from > us) return 0;
	return 1;
}
static uint32_t meter(const int32_t *value, int32_t *result)
{
	uint32_t ok;
	put(CONVERTERS, (value[0] & 0xff) | (value[1] & 0xff) << 8);
	put(METER, METER_START);
	ok = wait_clear(METER, METER_RUNS, 500);
	result[0] = get(METER_I); result[1] = get(METER_Q);
	put(METER, 0);
	return ok;
}
static void gain(uint32_t five, uint32_t amplifier, uint32_t mixer)
{
	if (five) change(AMPLIFIER_5G, 0x1f0, amplifier << 6 | mixer << 4);
	else change(AMPLIFIER_2G, 0x7c0000, amplifier << 20 | mixer << 18);
	change(LATER, 3 << 10, 3 << 10);
	change(FRONT, 0xfc000000, 2 << 26 | 0xdu << 28);
}
static void amplifier(uint32_t five, uint32_t on) { if (five) change(AMPLIFIER_5G, 8, 0x40002 | (on ? 8 : 0)); else change(AMPLIFIER_2G, 1 << 30, 0x3000 | (on ? 1 << 30 : 0)); }
static void prepare(uint32_t five)
{
	uint32_t width = get(WIDTH) & 3;
	old = width;
	change(WIDTH, 3, 1);
	change(MIXER, 3, 0); change(RESET, 0, 0x100); change(RESET, 0x100, 0); change(MIXER, 0, 3);
	change(FILTERS_MODE, 0x710000, 0x30820000 | (five ? 3 << 20 : 1 << 16 | (width == 0 ? 5 : width == 1 ? 4 : 3) << 20));
	change(FRONT, 3, 0x402); change(MIXER, 0, 3); change(LATER, 0, 0x10000); change(FILTERS, 3 << 21, 1 << 21 | 1 << 23);
	rom_delay(10);
	change(CONVERTER_WAY, 0x3f00, 0x800); put(0x63a8, 0);
	change(TABLES_USED, 0x3000, 0x2000);
	rom_delay(5);
}
static void leave(uint32_t five)
{
	if (five) { change(AMPLIFIER_5G, 0x2000 | 0x40002, 8); } else change(AMPLIFIER_2G, 0x800000 | 0x3000, 1 << 30);
	change(AMPLIFIERS_ON, 0x20, 0);
	put(METER, 0);
	change(FILTERS_MODE, 0x20800000, 0); change(FRONT, 0x400, 0); change(FILTERS, 1 << 23, 0);
	change(WIDTH, 3, old);
	change(TABLES_USED, 0, 0x3000);
}
/* the seven values of the hardware */
static uint32_t by_hardware(void)
{
	uint32_t ok, way = get(GAIN_WAY);
	put(GAIN_WAY, 7);
	change(LEVEL_CONTROL, FILTER | PEAK, OFFSET);
	change(0x1a644, 1u << 31, 0); change(0x1a704, 1u << 31, 0); change(0x1a2d8, 2, 0);
	put(BASEBAND, 1);
	change(LEVEL_CONTROL, 0, RUN);
	ok = wait_clear(LEVEL_CONTROL, RUN, 20000);
	put(BASEBAND, 0);
	change(LEVEL_CONTROL, OFFSET, 0);
	put(GAIN_WAY, way);
	for (uint32_t i = 0; i < 7; i++) {
		uint32_t v = get(RESULTS + 4 * (i / 2)) >> 16 * (i & 1);
		for (uint32_t q = 0; q < 2; q++) if (((radio_offset.measured[i][q] = v >> 8 * q) - 20u) > 215) ok = 0;
	}
	return ok;
}
static int32_t round_by(int32_t v, uint32_t bits) { return (v + (1 << (bits - 1))) >> bits; }
static void store(uint32_t at, uint32_t clear, const int32_t *v)
{
	put(TABLE_AT, at);
	put(TABLE_DATA, (clear ? 0 : get(TABLE_DATA) & 0xffff0000) | (v[0] & 0xff) | (v[1] & 0xff) << 8);
}
uint32_t radio_offsets(uint32_t five)
{
	/* how much of its full contribution to the offset is left at each step, in 1/65536: first amplifier 2.4 and 5 GHz, mixer 2.4 and 5 GHz */
	static const uint32_t first[2][8] = { { 166, 364, 1012, 1504, 3152, 6240, 12032, 65536 }, { 756, 1576, 3200, 6976, 13376, 20992, 65536, 0 } },
		mixer[2][4] = { { 19328, 27136, 41472, 65536 }, { 19840, 27904, 42240, 65536 } };
	/* the same for the second amplifier, and how much the third one adds to it, in 1/256 */
	static const uint16_t second[4] = { 349, 313, 282, 256 }, third[3] = { 978, 504, 256 };
	uint32_t from = get(CLOCK), top = five ? 6 : 7, ok;
	int32_t value[2] = { 0x40, 0x40 }, low[2], high[2], now[2], rest[2], base[2], a[2], b[2], c[2];
	put(BASEBAND, 0);
	prepare(five);
	amplifier(five, 0);
	ok = by_hardware();
	if (five) change(AMPLIFIER_5G, 0, 0x2000); else change(AMPLIFIER_2G, 0, 0x800000);
	change(AMPLIFIERS_ON, 0, 0x20);
	amplifier(five, 1);
	change(CONVERTER_A, 0xf, 6); change(CONVERTER_B, 0xf, 6); change(CONVERTER_WAY, 3, 0);
	/* how much the meter moves with the converters */
	gain(five, 0, 0);
	ok &= meter(value, low); value[0] = value[1] = 0xc0; ok &= meter(value, high);
	for (uint32_t q = 0; q < 2; q++) { radio_offset.slope[q] = (high[q] - low[q]) / 128; if (!radio_offset.slope[q]) ok = 0; value[q] = 0x80; }
	gain(five, top, 3);
	for (uint32_t i = 0; i < 6 && ok; i++) {
		ok &= meter(value, now);
		for (uint32_t q = 0; q < 2; q++) {
			value[q] -= now[q] / radio_offset.slope[q];
			value[q] = value[q] < 0 ? 0 : value[q] > 255 ? 255 : value[q];
		}
	}
	for (uint32_t q = 0; q < 2; q++) { radio_offset.found[q] = value[q]; if (value[q] < 20 || value[q] > 235) ok = 0; }
	leave(five);
	radio_offset.ok = ok; radio_offset.us = get(CLOCK) - from; radio_offset.failed += !ok;
	/* in 1/1024 of a step of the converters: a, b, c what the later amplifiers contribute; base without them; rest what comes from the first two at full gain */
	for (uint32_t q = 0; q < 2; q++) {
		const uint8_t (*m)[2] = radio_offset.measured;
		a[q] = (m[6][q] - m[3][q]) * 591 / 2;
		b[q] = (m[5][q] - m[3][q]) * 726 / 2 - a[q];
		c[q] = (m[4][q] - m[3][q]) * 5642 / 2 - a[q] - b[q];
		base[q] = m[0][q] * 1024 - a[q] - b[q] - c[q];
		rest[q] = (value[q] - m[0][q]) * 1024;
	}
	for (uint32_t i = 0; i < 32; i++) {
		int32_t v[2] = { 0x80, 0x80 };
		if (ok) for (uint32_t q = 0; q < 2; q++) {
			int32_t part = (rest[q] >> 2) * (int32_t)(mixer[five][i & 3] >> 6) >> 8;		/* no 64 bit numbers needed */
			v[q] = round_by(base[q] + ((part >> 2) * (int32_t)(first[five][i >> 2] >> 3) >> 11), 10);
			v[q] = v[q] < 0 ? 0 : v[q] > 255 ? 255 : v[q];
		}
		store(0x300 + 4 * i, 0, v);
	}
	for (uint32_t i = 0; i < 16; i++) {
		int32_t v[2] = { 0, 0 };
		if (ok && (i & 3) < 3) for (uint32_t q = 0; q < 2; q++) v[q] = round_by(second[i >> 2] * (c[q] + round_by(b[q] * third[i & 3], 8)), 18);
		store(0x380 + 4 * i, 1, v);
	}
	return ok;
}
