// SPDX-License-Identifier: MIT
/* The calibration in the chip's one-time memory, see "One-time memory" in HARDWARE.md. Only calculates: test/ runs it on the PC */
#include "otp.h"

enum { CRYSTAL = 0x40, CRYSTAL_FLAGS = 0x11, KIND = 0x24, THERMO = 0x1f0c, THERMO_FLAGS = 0x1f13, THERMO_MORE = 0x1f14, COMPENSATION = 0x89, MAY_BURN = 0x1fa4 };	/* places in the board data */

static uint32_t bits(const uint8_t *b, uint32_t at, uint32_t n) { b += at >> 3; return (b[0] | b[1] << 8 | b[2] << 16) >> (at & 7) & ((1u << n) - 1); }

static uint32_t crystal(uint8_t *board, const uint8_t *otp)
{
	int8_t in, out;
	if (otp[10] && otp[1] & 4) { in = otp[10]; out = otp[9]; }
	else if (otp[9] && otp[1] & 8) in = out = otp[9];
	else if (otp[5] || otp[3]) { in = otp[5]; out = otp[3]; }
	else if (board[MAY_BURN] & 1) { in = board[MAY_BURN + 2]; out = board[MAY_BURN + 1]; }	/* the closed program burns these into the chip and takes them from there. We only take them */
	else return 0;
	board[CRYSTAL] = (in + 110) & 0x7f; board[CRYSTAL + 1] = (out + 110) & 0x7f; board[CRYSTAL_FLAGS] &= ~0x40;
	return 1;
}

static uint32_t thermometer(uint8_t *board, const uint8_t *otp)
{
	uint8_t t[16];
	for (uint32_t i = 0; i < 16; i++) t[i] = i < 13 ? otp[0x1bf + i] : 0;		/* bits() looks a little further */
	if (!(t[0] | t[1] | t[2])) return 0;
	uint32_t two = t[8] | t[9] | t[10], more = bits(t, 46, 9) | bits(t, 38, 8) << 18;
	if (two) more |= bits(t, 55, 9) << 9;
	for (uint32_t i = 0; i < (two ? 2 : 1); i++) {
		int32_t x0 = bits(t, 64 * i, 10), x1 = bits(t, 64 * i + 10, 10), x2 = bits(t, 64 * i + 20, 9), x3 = bits(t, 64 * i + 29, 9), gain = 0, offset = 0;
		if (x0 != x1 && x2 != x3) {
			gain = (x0 - x1) * (1 << 17) / ((x2 - x3) * 700);
			offset = ((x2 - x3) * ((x1 - 500) * 1024 + 0x57544) / ((x0 - x1) * 1024) - x3) / 2;
		}
		board[THERMO + 4 * i] = gain; board[THERMO + 4 * i + 1] = gain >> 8; board[THERMO + 4 * i + 2] = offset;
	}
	if (!board[COMPENSATION] && board[THERMO_FLAGS] & 1) board[COMPENSATION] = 0xbd;
	for (uint32_t i = 0; i < 4; i++) board[THERMO_MORE + i] = more >> 8 * i;
	return 2;
}

uint32_t otp_calibrate(uint8_t *board, const uint8_t *otp)
{
	if (otp[0x15] & 0x40) board[KIND] = 17;
	else if (otp[0x156] & 1) board[KIND] = 49;
	return crystal(board, otp) | thermometer(board, otp);
}
