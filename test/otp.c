// SPDX-License-Identifier: MIT
/* Calibration out of the one-time memory: made-up contents with known results. With arguments BOARD.bin OTP.bin RESULT.bin: a real chip against what the closed program made of it */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../fw/otp.h"

static uint8_t board[8124], otp[OTP_BYTES + 16];
static void put(uint32_t at, uint32_t n, uint32_t v) { for (uint32_t i = 0; i < n; i++) if (v >> i & 1) otp[0x1bf + (at + i) / 8] |= 1 << (at + i) % 8; }
static void set(uint32_t at, uint32_t x0, uint32_t x1, uint32_t x2, uint32_t x3) { put(at, 10, x0); put(at + 10, 10, x1); put(at + 20, 9, x2); put(at + 29, 9, x3); }
static void check(const char *what, int32_t got, int32_t want) { if (got != want) { printf("%s: %d instead of %d\n", what, got, want); exit(1); } }
static uint32_t load(const char *name, uint8_t *to, uint32_t n) { FILE *f = fopen(name, "rb"); uint32_t r = f ? fread(to, 1, n, f) : 0; if (f) fclose(f); return r; }

int main(int n, char **v)
{
	if (n == 4) {
		static uint8_t want[8124]; uint32_t bad = 0;
		if (load(v[1], board, sizeof board) != sizeof board || load(v[2], otp, sizeof otp) != sizeof otp || load(v[3], want, sizeof want) != sizeof want) { printf("cannot read the files\n"); return 1; }
		otp_calibrate(board, otp);
		for (uint32_t i = 0; i < sizeof board; i++) bad += board[i] != want[i];
		printf("calibration of a real chip: %u of %zu bytes different from the closed program's\n", bad, sizeof board);
		return bad != 0;
	}
	check("empty", otp_calibrate(board, otp), 0);
	for (uint32_t i = 0; i < sizeof board; i++) check("empty memory changes nothing", board[i], 0);
	board[0x1fa4] = 1; board[0x1fa5] = 0x9c; board[0x1fa6] = 0x92; board[0x11] = 0xff;
	check("values that the closed program would burn", otp_calibrate(board, otp), 1);
	check("first capacitor", board[0x40], 0); check("second capacitor", board[0x41], 10); check("flag", board[0x11], 0xbf);
	otp[3] = 1; otp[5] = 2; otp_calibrate(board, otp); check("oldest place", board[0x40] << 8 | board[0x41], 112 << 8 | 111);
	otp[9] = 0xff; otp_calibrate(board, otp); check("9 does not count without its bit", board[0x40], 112);
	otp[1] = 8; otp_calibrate(board, otp); check("one value for both", board[0x40] << 8 | board[0x41], 109 << 8 | 109);
	otp[1] = 12; otp[10] = 5; otp_calibrate(board, otp); check("newest place", board[0x40] << 8 | board[0x41], 115 << 8 | 109);
	set(0, 700, 300, 400, 100); put(38, 8, 0x5a); put(46, 9, 0x101); put(55, 9, 0x1ff);
	check("thermometer", otp_calibrate(board, otp), 3);
	check("gain", (int16_t)(board[0x1f0c] | board[0x1f0d] << 8), 249); check("offset", (int8_t)board[0x1f0e], 5);	/* 300 * 152900 / 409600 = 111; (111 - 100) / 2 */
	check("rest", board[0x1f14] | board[0x1f15] << 8 | board[0x1f16] << 16 | board[0x1f17] << 24, 0x5a << 18 | 0x101); check("no second set", board[0x1f10], 0);
	set(64, 300, 700, 100, 400); otp_calibrate(board, otp);
	check("second gain", (int16_t)(board[0x1f10] | board[0x1f11] << 8), 249); check("second offset", (int8_t)board[0x1f12], 5);	/* -300 * 562500 / -409600 = 411; (411 - 400) / 2 */
	check("rest with it", board[0x1f14] | board[0x1f15] << 8 | board[0x1f16] << 16 | board[0x1f17] << 24, 0x5a << 18 | 0x1ff << 9 | 0x101);
	printf("calibration: 3 places of the crystal, 2 sets of the thermometer, nothing measured\n");
	return 0;
}
