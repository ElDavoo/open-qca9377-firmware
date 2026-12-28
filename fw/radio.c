/* SPDX-License-Identifier: MIT */
/*
 * The radio. The ROM contains the low layer: tables of register values, synthesizer, gain control, reset, queues. For the part that depends on the
 * chip it wants a function that fills a state and gives a table of functions; the vendor has that in the closed firmware, this is ours.
 */
#include "radio.h"
#include "bluetooth.h"
#include "tables.h"
void *rom_alloc(uint32_t, uint32_t);
void *rom_board(void);
void rom_pool(uint32_t, uint32_t, uint32_t), rom_delay(uint32_t);
uint32_t rom_radio_attach(void *, uint8_t *), rom_radio_reset(struct channel *, uint32_t, uint32_t, uint32_t);
void rom_ops_a(void *), rom_ops_b(void *), rom_ops_c(void *), rom_ops_d(void *), rom_default_part(void);
enum { LOAD_TABLES = 0x4131b0, CHIP_ATTACH = 0x407db0, CHIP_OPS = 0x407d98, CHIP_OPS2 = 0x407dac, DEFAULT_PART = 0x413808, STATE_SIZE = 0xed0, CHANNELS = 0x4137e0 };
enum { QUEUES = 0x4085c0, TX_QUEUES = 0x4085c4, THIRD = 0x4085c8, ANTENNAS = 0x4082ac, POWER = 0x407f20, QUEUES_RESET = 0x408288 };
enum { CONVERTER0 = 0x6284, CLOCK_ON = 1 << 19, CLOCK_RUN = 1 << 18, CLOCK_TEST = 1 << 17, RX_DELAY = 0x1a254, BASEBAND = 0x1a20c, ANTENNAS_RX = 0x1a2a0, ANTENNAS_CAL = 0x1a2c0,
	LEVEL_CONTROL = 0x1a2c4, RESETS = 0x1000, ANALOGUE_RESET = 1 << 6 };
enum { NOISE_PART = 0x407c78, CONVERTER_PART = 0x407dc8, FILTER_PART = 0x407dd8 };
uint8_t radio_mac[8];
uint32_t radio_seen[32];				/* for the lab: how often each function of the table was called */

static void change(uint32_t reg, uint32_t clear, uint32_t set) { put(reg, (get(reg) & ~clear) | set); }

#define SEEN(n) (radio_seen[n]++)
uint32_t radio_results[8];
enum { CHANNEL = 0x407cc8 };
/* the tables of the receive filters lie in the ROM, pairs of register and value: 0 normal, 1 for the other clock, 2 while calibrating */
static uint32_t filters(uint32_t kind)
{
	static const uint32_t table[3] = { 0x957e60, 0x975bf0, 0x9589c0 };
	SEEN(12);
	if (kind < 3) for (uint32_t a = table[kind]; a < table[kind] + 181 * 8; a += 8) put(REG(a), REG(a + 4));
	return 0;
}
/*
 * The level control unit does one calibration at a time: choose it (CAL_*), baseband on, set CAL_RUN, which falls when it is done.
 * At least one receive antenna has to be on: the ROM's own version switches all of them off, and its calibration never ends.
 */
enum { CAL_RUN = 1, CAL_NOISE = 1 << 1, CAL_OFFSET = 1 << 11, CAL_NOISE_WAIT = 1 << 15, CAL_FILTER = 1 << 16, CAL_NOISE_KEEP = 1 << 17, CAL_PEAK = 1 << 20,
	FILTER_TIMES = 0x1a2cc, FILTER_RESULT = 0x1a2d0, NOISE_VALUE = 0x19e1c };
static uint32_t wait_clear(uint32_t reg, uint32_t bits, uint32_t us)
{
	for (; us; us -= us < 10 ? us : 10) { if (!(get(reg) & bits)) return 1; rom_delay(10); }
	return 0;
}
static uint32_t level_calibration(uint32_t which)
{
	uint32_t ok;
	change(LEVEL_CONTROL, CAL_FILTER | CAL_PEAK | CAL_OFFSET, which);
	put(BASEBAND, 1); rom_delay(10);
	change(LEVEL_CONTROL, 0, CAL_RUN);
	ok = wait_clear(LEVEL_CONTROL, CAL_RUN, 20000);
	put(BASEBAND, 0);
	change(LEVEL_CONTROL, which, 0);
	return ok;
}
static uint32_t filter_calibration(void)
{
	/* how long the unit counts, by bandwidth (20, 40, 80 MHz) and clock */
	static const uint16_t times[6][2] = { { 0x33, 0x10d }, { 0x2f, 0xf4 }, { 0x1a, 0x106 }, { 0x17, 0xef }, { 0xd, 0x144 }, { 0xc, 0x127 } };
	uint32_t antennas_were = get(ANTENNAS_RX) & 7, clock = get(0x1a208) >> 10 & 1, row = (get(0x1a204) & 3) * 2 + clock, ok;
	if (row > 5) row = clock;
	put(BASEBAND, 0);
	change(ANTENNAS_RX, 7, 1);
	filters(2);
	change(FILTER_TIMES, 0x3fffffff, times[row][0] | (uint32_t)times[row][1] << 10);
	change(FILTER_RESULT, 0xffc07, 0x60001);
	change(0x1a2d8, 2, 0); change(0x1a644, 1u << 31, 0); change(0x1a704, 1u << 31, 0);
	ok = level_calibration(CAL_FILTER);
	change(ANTENNAS_RX, 7, antennas_were);
	filters(clock);
	if (!ok) return 0;
	change(FILTER_RESULT, 0xf8, (get(FILTER_RESULT) >> 20 & 0x1f) << 3);	/* use what it found */
	return level_calibration(CAL_PEAK) ? 3 : 1;
}
/*
 * Sending: the mixer lets a little of its own oscillator through, which spoils every frame. The unit measures that for each gain step it uses and keeps the
 * corrections in a table (as on the AR9485, see ath9k: AR_PHY_CL_CAL_CTL, AR_PHY_CL_TAB_0). Bit 30: use the table.
 */
enum { LEAK_CONTROL = 0x1a2d8, LEAK_PARALLEL = 1, LEAK_MEASURE = 2, LEAK_USE = 1 << 30, LEAK_TABLE = 0x1a300, LEAK_DONE = 1 << 19 };
uint32_t carrier_leak(void)
{
	uint32_t ok;
	for (uint32_t i = 0; i < 16; i++) put(LEAK_TABLE + 4 * i, 0);
	put(BASEBAND, 0);
	change(LEAK_CONTROL, LEAK_USE, LEAK_PARALLEL | LEAK_MEASURE);
	change(LEVEL_CONTROL, LEAK_DONE, 0);
	ok = level_calibration(0);
	ok |= (get(LEVEL_CONTROL) & LEAK_DONE) != 0 ? 2 : 0;
	change(LEAK_CONTROL, LEAK_MEASURE, LEAK_USE);
	put(BASEBAND, 1);
	return ok;
}
/* the noise floor: start from a usual value (dBm), then let the unit measure it on its own */
static uint32_t noise_floor(int32_t dbm)
{
	uint32_t was = get(NOISE_VALUE) & 0x1ff, control = get(LEVEL_CONTROL) & ~(CAL_NOISE_KEEP | CAL_NOISE_WAIT | CAL_NOISE), ok;
	change(NOISE_VALUE, 0x1ff, (uint32_t)(dbm * 2) & 0x1ff);
	put(LEVEL_CONTROL, control); put(LEVEL_CONTROL, control | CAL_NOISE);
	ok = wait_clear(LEVEL_CONTROL, CAL_NOISE, 20000);
	change(NOISE_VALUE, 0x1ff, was);
	put(LEVEL_CONTROL, control | CAL_NOISE_KEEP | CAL_NOISE_WAIT | CAL_NOISE);
	return ok;
}
#define ROM_TABLE(at, n) (((uint32_t (**)())REG(at))[n])	/* tables of the ROM's parts: function n */
/* let the baseband measure the offsets of the converters once while it starts: start value from the table (two times 7 and 8 bits), short start delay */
enum { DELAY_NORMAL = 0x6e0, DELAY_SHORT = 0x6e, OFFSETS = 0x19e04, OFFSET_NOMINAL = 0x19e44, OFFSET_HOLD = 0x19e08, HOLD = 1 << 22, OFFSET_TRACK = 0x19e74, TRACK = 1 << 17 };
static void converter_offsets(void)
{
	uint32_t nominal = get(OFFSET_NOMINAL);
	change(OFFSET_HOLD, 0, HOLD);
	change(OFFSETS, 0x1ffff, (nominal >> 16 & 0x7f) << 1 | (nominal << 1 & 0xff) << 8);
	change(OFFSET_TRACK, 0, TRACK);
	put(BASEBAND, 0); put(RX_DELAY, DELAY_NORMAL); put(BASEBAND, 1);
	rom_delay(5);
	change(OFFSET_TRACK, TRACK, 0);
	change(OFFSET_HOLD, HOLD, 0);
}
static uint32_t high_band;
/* which of the two gain tables counts, together with bits 24 and 25 of the limits (0x19e44). Bit 31, set by the tables of the ROM, has to go: with it the channel is busy all the time */
enum { GAIN_TABLES = 0x1a340 };
/* for receiving: filters, offsets, noise floor */
uint32_t radio_calibrate(uint32_t what, uint32_t only)
{
	(void)what; (void)only; SEEN(0);
	put(BASEBAND, 0);
	change(0x198d8, 1 << 18, 0); change(0x198d4, 1 << 18, 0);
	change(0x1a2d8, 1 << 30, 0); change(0x1a650, 1u << 31, 0);
	put(0x19894, 0x2400); change(0x19898, 1 << 8, 0);
	change(0x198dc, 1, 0); change(0x1a6ec, 1, 0);
	change(CONVERTER0, 0, 1 << 5);
	change(0x19e08, 1 << 22, 0); change(0x19e74, 1 << 17, 0);
	put(ANTENNAS_RX, 1); put(ANTENNAS_CAL, 1);
	radio_results[0] = filter_calibration();
	put(GAIN_TABLES, high_band ? 0 : 1 << 29);
	radio_results[4] = radio_offsets(high_band);
	radio_results[1] = ROM_TABLE(CONVERTER_PART, 0)(0);	/* 0: only does something at 80 MHz. (1 measures always, but the second time it never ends and leaves the receiver deaf) */
	converter_offsets();
	radio_results[2] = noise_floor(-114);
	radio_results[3] = get(LEVEL_CONTROL);
	return 1;
}
static uint32_t nothing1(void) { SEEN(1); return 0; }
static uint32_t nothing2(void) { SEEN(2); return 0; }
static uint32_t nothing3(void) { SEEN(3); return 0; }		/* which of two stored channels */
/* for experiments: values that are written after the tables (tables.c). Pairs of register and value, 0 ends it */
static uint32_t newer_values(void)
{
	SEEN(4);
	for (const uint32_t *v = radio_values[REG(CHANNEL) & 0xffff ? (REG(CHANNEL) & 0xffff) > 3000 : 0]; v && v[0]; v += 2) put(v[0], v[1]);
	return 0;
}
static void converters(uint32_t how, uint32_t on)		/* off before the registers are loaded, on afterwards */
{
	(void)how; SEEN(5);
	if (!on) { change(CONVERTER0, CLOCK_ON, 0); change(CONVERTER0, CLOCK_TEST, 0); return; }
	put(RX_DELAY, DELAY_SHORT);
	change(CONVERTER0, 0, CLOCK_ON); change(CONVERTER0, 0, CLOCK_RUN);
}
static uint32_t nothing6(void) { SEEN(6); return 0; }		/* results of earlier calibrations for this channel */
static uint32_t nothing7(void) { SEEN(7); return 0; }
static uint32_t nothing8(void) { SEEN(8); return 0; }		/* are they complete? */
static uint32_t nothing(void) { SEEN(9); return 0; }

static void *const ops[80] = { radio_calibrate, nothing1, nothing2, nothing3, newer_values, converters, nothing6, nothing7, nothing8, [9 ... 18] = nothing, filters, [20 ... 79] = nothing };

static void chip_attach(uint32_t *radio)
{
	uint8_t *state = rom_alloc(0, STATE_SIZE);
	rom_memset(state, 0, STATE_SIZE);
	REG(CHIP_OPS) = (uint32_t)ops;
	*radio = (uint32_t)state;
	rom_ops_a(radio);
	*(uint32_t *)state = (uint32_t)rom_alloc(0, REG(CHANNELS) * 3);
	rom_ops_b(radio); rom_ops_c(radio); rom_ops_d(radio);
	REG(CHIP_OPS2) = (uint32_t)ops;
}
void chip_attach_for_lab(uint32_t *r) { chip_attach(r); }
static uint32_t antennas(uint32_t receive, uint32_t number) { (void)receive; (void)number; return 1; }	/* mask for a number of streams: there is only one */
/*
 * The transmit power of a channel. The ROM has a function for it (0x94cc24), but it crashes: it reads from an odd address. These are its parts:
 * the power of each rate out of the board data and the limit; the table of the amplifier (measured in the factory, in the one-time memory) and the correction
 * for its temperature; which way of control the board wants (5: open loop with a correction for the temperature); the present temperature.
 * The last part has to be repeated every 2 seconds.
 */
enum { RATE_POWER = 0x40a310, RATE_POWER_NOW = 0x40a308, BOARD = 0x40a2e0, BOARD_CONTROL = 0x42, TABLE_AT = 0x1a7f0, TABLE_DATA = 0x1a7f4, SECOND_TABLE = 0xe08 };
void rom_power_rates(struct channel *, uint16_t *, uint32_t, uint32_t), rom_power_table(struct channel *, uint16_t *), rom_power_way(uint32_t), rom_power_open_loop(void), rom_power_temperature(struct channel *);
static struct channel power_channel;
static uint8_t allowed_dbm, allowed_gain;				/* nothing until the host says so: then nothing is sent */
/* channels of 10 and 5 MHz: half and a quarter of the power, so that no more of it falls on each MHz */
uint32_t radio_slower;
void radio_allowed(uint32_t dbm, uint32_t gain) { allowed_dbm = dbm > 3 * radio_slower ? dbm - 3 * radio_slower : 0; allowed_gain = gain; }
/*
 * Half dBm for a rate as in transmit.h, width 0-2: 20, 40, 80 MHz. The table: 4 rates 802.11b, 8 OFDM; HT 20 MHz with one stream (8) and two (8), the same for 40; VHT 20 MHz with one
 * stream (10) and two (10), the same for 40 and 80
 */
uint32_t radio_power_wide(uint32_t rate, uint32_t width)
{
	const uint16_t *t = (const uint16_t *)RATE_POWER;
	uint32_t p = (rate & 0xc0) == 0xc0 ? t[44 + 20 * width + (rate & 15)] : rate & 0x80 ? t[12 + 16 * width + (rate & 7)] : rate & 0x40 ? t[rate & 3] : t[4 + (rate & 7)];
	return !allowed_dbm ? 0 : p > 2u * allowed_dbm ? 2u * allowed_dbm : p;
}
uint32_t radio_power(uint32_t rate) { return radio_power_wide(rate, 0); }
uint32_t radio_number(uint32_t mhz) { return mhz == 2484 ? 14 : mhz < 3000 ? (mhz - 2407) / 5 : (mhz - 5000) / 5; }
/* our address (frames to it are acknowledged), the network and our number in it. The mask: every bit of the address counts, or we would acknowledge what is meant for others */
enum { OWN = 0x18000, NETWORK = 0x18008, OWN_MASK = 0x180e0 };
void radio_address(const uint8_t *own, const uint8_t *network, uint32_t number, const uint8_t *mask)
{
	put(OWN, own[0] | own[1] << 8 | own[2] << 16 | (uint32_t)own[3] << 24);
	put(OWN + 4, (get(OWN + 4) & 0xffff0000) | own[4] | own[5] << 8);
	put(OWN_MASK, mask[0] | mask[1] << 8 | mask[2] << 16 | (uint32_t)mask[3] << 24); put(OWN_MASK + 4, mask[4] | mask[5] << 8);
	put(NETWORK, network[0] | network[1] << 8 | network[2] << 16 | (uint32_t)network[3] << 24);
	put(NETWORK + 4, (number & 0x3fff) << 16 | network[4] | network[5] << 8);
}
uint32_t no_power;
static void power(struct channel *c, uint32_t limit, uint16_t *result)
{
	uint32_t second[10];
	uint16_t correction = 0, *rates = (uint16_t *)RATE_POWER;
	uint32_t way = ((uint8_t *)REG(BOARD))[BOARD_CONTROL];
	SEEN(10);
	if (no_power) return;
	if (limit > 2 * allowed_dbm) limit = 2 * allowed_dbm;
	REG(RATE_POWER_NOW) = RATE_POWER;
	rom_power_rates(c, rates, limit, 0);
	for (uint32_t i = 0; i < 10; i++) { put(TABLE_AT, SECOND_TABLE + 4 * i); second[i] = get(TABLE_DATA); }
	rom_power_table(c, &correction);		/* also writes the table of a second antenna, which this chip has not: there is something else */
	for (uint32_t i = 0; i < 10; i++) { put(TABLE_AT, SECOND_TABLE + 4 * i); put(TABLE_DATA, second[i]); }
	*result = rates[7];
	rom_power_way(c->freq < 3000 ? way >> 4 & 7 : way & 7);
	rom_power_open_loop();
	power_channel = *c;
	rom_power_temperature(c);
}
void radio_temperature(void) { if (power_channel.freq) rom_power_temperature(&power_channel); }
/*
 * The synthesizer. The ROM's function calculates for an earlier revision of the chip, whose divider on 5 GHz was 4 instead of 3: with it we would listen at 4170 MHz instead of 5560.
 * Frequency = (whole + fraction / 2^22) * crystal * 3 * (divider + 1) / 20, on 2.4 GHz / 40. The divider for each range is in DIVIDERS. SYNTH: whole << 2, fraction << 10, bit 0: there is
 * a fraction, bit 1: hold while it is written. Checked with the values the original leaves behind.
 */
enum { SYNTH = 0x61a4, SYNTH_HOLD = 1 << 1, SYNTH_LOW = 0x61a8, SYNTH_START = 0x61b8, DIVIDERS = 0x61bc, RANGE = 0x6194, BAND = 0x6284, CRYSTALS = 0x413850, SET_CHANNEL = 0x413860 };
static void synthesizer(const struct channel *c, uint32_t crystal)
{
	uint32_t f = c->middle, low = f < 4800, d = get(DIVIDERS), range = low || f < 5050 ? 0 : f < 5300 ? 1 : f < 5700 ? 2 : 3, by, whole, rest, part = 0, less = low ? 16 : 18;
	if (crystal == ~0u) return;
	change(SYNTH_START, 1 << 2, 0); change(SYNTH_START, 0, 1 << 2);
	if (low) change(SYNTH_LOW, 0, 1u << 31);
	d = low ? d >> 28 & 7 : range < 2 ? d >> 25 & 7 : d >> 22 & 7;
	by = ((const uint16_t *)CRYSTALS)[crystal] * 3 * (d + 1);
	f *= low ? 40 : 20;
	whole = f / by; rest = f % by;
	for (uint32_t i = 0; i < 22; i++) { rest *= 2; part = part * 2 + (rest >= by); if (rest >= by) rest -= by; }
	part += 2 * rest >= by;
	if (part < less) { whole--; part += 1 << 22; }		/* the original is always a little lower */
	part -= less;
	change(SYNTH, 0, SYNTH_HOLD);
	change(BAND, 1 << 16, low << 16); change(BAND, 0, 1 << 17);
	change(RANGE, 3 << 2, range << 2);
	put(SYNTH, part << 10 | (whole & 0xff) << 2 | SYNTH_HOLD | (part != 0));
	change(SYNTH, SYNTH_HOLD, 0);
}
static void queues(void) { SEEN(11); }		/* the queues for sending after a reset: none yet */
/* once after power on: supply and clocks of the radio on this chip (type 0xe in the upper bits of 0x8f0). What the single bits mean is not known */
static void radio_supply(void)
{
	change(0xb3c, 0x3d8, 0x1c8);
	change(0xb3c, 0, 0x8e40cb);
	change(0xb3c, 0, 0x300);
	put(0xb40, 0x20000);
	change(0xb3c, 0x3000, 0x1002800);
	change(0x90c, 0, 0x31b09f);
	change(0xb3c, 1, 0x400);
	change(0x3a000, 0, 1 << 22);
	change(0x1a580, 6, 0x179);
	change(0xa14, 0, 0x5001);
	change(0xab8, 0xff, 0xb);
}
int radio_init(void)
{
	change(RESETS, ANALOGUE_RESET, 0);
	radio_supply();
	REG(0x4087b0) = 1;			/* "already switched to one antenna": or the ROM changes registers for that which this chip does not have */
	REG(DEFAULT_PART) = (uint32_t)rom_default_part;
	REG(CHIP_ATTACH) = (uint32_t)chip_attach;
	REG(QUEUES) = 0x9481fc; REG(TX_QUEUES) = 0x949fd0; REG(THIRD) = 0x94ae28;	/* more parts of the ROM that are only reached through pointers */
	if (!rom_radio_attach(rom_board(), radio_mac)) return 0;
	REG(LOAD_TABLES) = (uint32_t)tables_load; REG(SET_CHANNEL) = REG(SET_CHANNEL + 4) = (uint32_t)synthesizer;
	REG(ANTENNAS) = (uint32_t)antennas;
	REG(POWER) = (uint32_t)power;
	REG(QUEUES_RESET) = (uint32_t)queues;
	return 1;
}
uint32_t radio_used;			/* it has been set up: before that nobody may read its registers */
uint32_t radio_width = 20;
uint32_t radio_mode_mhz(uint32_t mode) { return mode == 10 ? 80 : mode == 6 || mode == 7 || mode == 9 ? 40 : 20; }
static uint32_t channel_wide(uint32_t freq, uint32_t middle, uint32_t mode)
{
	high_band = freq > 3000;
	struct channel c = { .freq = freq, .middle = middle, .mode = mode, .power = allowed_dbm, .gain = allowed_gain, .limit = 2 * allowed_dbm };
	radio_width = radio_mode_mhz(mode);
	radio_used = 1;
	return rom_radio_reset(&c, 0, 1, 1);
}
uint32_t radio_channel(uint32_t freq) { return channel_wide(freq, freq, freq < 3000 ? MODE_11G : MODE_11A); }
/*
 * Ready to receive on a channel. The reset calibrates only from the second time on. Then the unit shared with Bluetooth: without it the preamplifier is not
 * ours and only a few frames arrive. The restart of the baseband afterwards is needed too: without it ten times as many false detections.
 */
/*
 * "The channel is busy" is measured against a noise floor that has to be loaded into the baseband (as ath9k_hw_loadnf does; the bits have its names). Without one the signal flickers: 20000
 * to 40000 times per second free for some microseconds, also in the middle of other people's frames. Then we talk into them, and in silence never find the 40 us that must be free before
 * sending. -104 dBm is where the flickering stops with our gain; from -108 on everything counts as busy.
 */
enum { FLOOR = 0x19e1c, CONTROL = 0x1a2c4, LOAD = 1 << 1, ENABLE_NF = 1 << 15, NO_UPDATE_NF = 1 << 17, NOISE = -104 };
/* only works while the receiver runs: so it is tried again from radio_adapt() until the register shows the value */
struct { uint32_t loads, missing; } radio_floor;
static void load_floor(int32_t dbm)
{
	if ((get(FLOOR) >> 20 & 0x1ff) == (dbm & 0x1ff)) return;
	radio_floor.missing++;
	if (get(CONTROL) & LOAD) return;			/* still at it */
	radio_floor.loads++;
	change(FLOOR, 0x1ff, 2 * dbm & 0x1ff);
	change(CONTROL, ENABLE_NF | NO_UPDATE_NF, 0);
	change(CONTROL, 0, LOAD);
}
/*
 * MAC and radio were without power. The baseband kept its registers, but it was started again, and what it had measured itself is gone. The filters are what matters: without them five times as many
 * false detections, 92 instead of 96 % of the frames arrive, and TCP is a sixth slower. The registers do not show that something is missing.
 */
enum { LEAK_STEPS = 0x1a2dc, LEAK_HOLD = 0x1a400 };
static uint32_t leak_kept[4];
void radio_sleeps(void) { for (uint32_t i = 0; i < 4; i++) leak_kept[i] = get(LEAK_STEPS + 4 * i); }
void radio_awake(void)
{
	uint32_t hold = get(LEAK_HOLD);
	put(LEAK_HOLD, hold & ~(1u << 27));		/* the tables against the carrier leak hold anything now. We do not use them yet */
	for (uint32_t i = 0; i < 4; i++) put(LEAK_STEPS + 4 * i, leak_kept[i]);
	for (uint32_t i = 0; i < 16; i++) put(LEAK_TABLE + 4 * i, 0);
	put(LEAK_HOLD, hold);
	converter_offsets();
	change(FILTER_RESULT, 0, 1 << 16);		/* calibrate with the value that was found before; nobody has to wait for it */
	change(LEVEL_CONTROL, CAL_OFFSET | CAL_PEAK, CAL_FILTER);
	change(LEVEL_CONTROL, 0, CAL_RUN);
}
/*
 * The receiver counts from the noise floor. The original loads -109 dBm on 5 GHz and -110 on 2.4, and the host takes the result as dB over -95 dBm; so what we get with ours is too little. While
 * searching there is no time to load one. Then the receiver has a floor of its own, with which the result is the original's on 2.4 GHz and 6 dB more on 5 GHz (medians of 10 networks). Of a wide
 * frame it only counts 20 MHz.
 */
uint32_t radio_strength(uint32_t raw, uint32_t wide)
{
	uint32_t fast = high_band, loaded = (get(FLOOR) >> 20 & 0x1ff) == (NOISE & 0x1ff);
	int32_t s = (int32_t)raw + (loaded ? NOISE + (fast ? 109 : 110) : fast ? -6 : 0) + 3 * (int32_t)wide;
	return raw >= 0x80 || s < 1 ? 1 : s;
}
/*
 * How much a signal has to look like a frame before the receiver starts on it (names as in ath9k, whose "adaptive noise immunity" is the model: ISC licence, idea only): the power of the
 * cyclic prefix and the first step of the signal. Interference comes and goes within seconds, and while the receiver follows something that is none it is deaf, and nothing can be
 * sent. So the hardware counts the frames that turn out to be none, and the thresholds follow: up at once, down slowly. Level 2 is what the original has set in a quiet flat.
 */
enum { PREFIX_POWER = 0x19810, FIRST_STEP = 0x19e10, OFDM_FALSE = 0x1812c, OFDM_FALSE_WHICH = 0x18130, CCK_FALSE = 0x18134, CCK_FALSE_WHICH = 0x18138, TIME = 0x1054 };
enum { LEVELS = 8, USUAL = 2, EVERY = 100000, MANY = 100, FEW = 25, CALM = 10 };		/* microseconds; false ones in this time; times in a row */
static const uint8_t prefix_power[LEVELS] = { 4, 4, 4, 8, 12, 20, 28, 40 }, first_step[LEVELS] = { 4, 8, 12, 12, 12, 12, 14, 16 };
struct { uint32_t level, highest, false_ones, rounds; } radio_immunity;
static uint32_t immunity_time, calm;
static void immunity(uint32_t level)
{
	radio_immunity.level = level;
	if (level > radio_immunity.highest) radio_immunity.highest = level;
	change(PREFIX_POWER, 0x7f << 1, prefix_power[level] << 1);
	change(FIRST_STEP, 0x3f << 12, first_step[level] << 12);
	put(OFDM_FALSE_WHICH, 1 << 17); put(CCK_FALSE_WHICH, 1 << 25);			/* errors "OFDM timing" and "CCK timing" */
	put(OFDM_FALSE, 0); put(CCK_FALSE, 0);
	immunity_time = get(TIME);
}
void radio_adapt(void)
{
	uint32_t n, level = radio_immunity.level;
	if (get(TIME) - immunity_time < EVERY) return;
	load_floor(NOISE);
	n = get(OFDM_FALSE) + get(CCK_FALSE);
	radio_immunity.false_ones += n; radio_immunity.rounds++;
	calm = n < FEW ? calm + 1 : 0;
	if (n > MANY && level + 1 < LEVELS) level++;
	else if (calm >= CALM && level > USUAL) { level--; calm = 0; }
	immunity(level);
}
enum { SHARE = 0xf0ac, SHARE_2G = 0x1f6d, SHARE_5G = 0x81d6d, SHARE2 = 0xf148, SHARE2_ON = 0x12080003 };
/* neither in the ROM's tables nor in the newer ones; the original has them set while it runs. ath9k calls the first one AR_PHY_CCA_CTRL_0. Beacons are 8 to 9 dB stronger with them */
enum { BUSY_LEVELS = 0x19e20, BUSY_LEVELS_2G = 0xa6bbbce, GAIN_WAY = 0x19e6c, GAIN_WAY_BOTH = 4 };
/*
 * Channels of 10 and 5 MHz: the clock of baseband and MAC goes at half or a quarter of its speed, and everything takes twice or four times as long. What counts in this clock has to know that: the
 * microseconds, and the pauses, which are not twice as long. Values as in ath9k's ath9k_hw_init_global_settings. The answer to a frame waits 2 us less, as there
 */
static void slower(void)
{
	enum { MODE = 0x1a208, HALF = 0x20, QUARTER = 0x40, PER_US = 0x1801c, SLOT = 0x11070, ANSWER = 0x11030, AFTER_BAD = 0x110b0, PATIENCE = 0x18014, MHZ = 88, TX_DELAY = 0x1ff << 14, RX_DELAY = 0x3f << 23 };
	static const uint16_t us[3][4] = { { 9, 14, 92, 30 }, { 13, 30, 175, 61 }, { 21, 62, 340, 117 } };		/* slot, answer, after a damaged frame, how long to wait for an answer */
	static uint32_t was, usual;
	uint32_t n = radio_slower, mhz = MHZ >> n;

	if (!n && !was) return;
	if (!usual) usual = get(PER_US);
	change(MODE, HALF | QUARTER, n == 1 ? HALF : n == 2 ? QUARTER : 0);
	if (n) put(PER_US, (usual & ~(0x7fu | TX_DELAY | RX_DELAY)) | (mhz - 1) | ((usual & TX_DELAY) << n & TX_DELAY) | RX_DELAY); else put(PER_US, usual);
	put(SLOT, us[n][0] * mhz); put(ANSWER, us[n][1] * mhz); put(AFTER_BAD, us[n][2] * mhz); put(PATIENCE, us[n][3] * mhz << 16 | us[n][3] * mhz);
	was = n;
}
uint32_t radio_tune_wide(uint32_t freq, uint32_t middle, uint32_t mode)
{
	static uint32_t started;
	if (!started && !channel_wide(freq, middle, mode)) return 0;
	started = 1;
	if (!channel_wide(freq, middle, mode)) return 0;
	put(SHARE, freq < 3000 ? SHARE_2G : SHARE_5G); put(SHARE2, SHARE2_ON);
#ifndef BENCH
	bluetooth_band(freq >= 3000);
#endif
	if (freq < 3000) put(BUSY_LEVELS, BUSY_LEVELS_2G);
	put(GAIN_WAY, GAIN_WAY_BOTH);
	immunity(radio_immunity.level < USUAL ? USUAL : radio_immunity.level);
	slower();
	put(BASEBAND, 0); rom_delay(10); put(BASEBAND, 1);
	return 1;
}
uint32_t radio_tune(uint32_t freq) { return radio_tune_wide(freq, freq, freq < 3000 ? MODE_11G : MODE_11A); }
