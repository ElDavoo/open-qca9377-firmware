/* SPDX-License-Identifier: MIT */
/* Starts a firmware the way the Linux driver ath10k does it on SDIO: clock, host interest area, board data, OTP program, image. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chip.h"
enum { HI = 0x400800, HI_HTC = 0, HI_OPTION = 0x10, HI_SERIAL = 0x14, HI_BE = 0x44, HI_BOARD = 0x54, HI_BOARD_OK = 0x58, HI_BLOCK = 0x6c, HI_YIELD = 0x74, HI_TXPIN = 0x80,
	HI_DEVICE = 0xbc, HI_ACS = 0xc0, HI_OPTION2 = 0xcc, HI_SWAP = 0x104 };
static int hi_set(uint32_t item, uint32_t v) { return bmi_write(HI + item, &v, 4); }
static int hi_or(uint32_t item, uint32_t set, uint32_t clear) { uint32_t v; return bmi_read(HI + item, &v, 4) || hi_set(item, (v & ~clear) | set) ? -1 : 0; }
static int reg(uint32_t a, uint32_t clear, uint32_t set) { uint32_t v; return bmi_reg_read(a, &v) || bmi_reg_write(a, (v & ~clear) | set) ? -1 : 0; }

/* The PLL runs the processor at 176 MHz. Values per crystal frequency (index in the fuses: 48, 19.2, 24, 26, 37.4, 38.4, 40, 52 MHz) */
static int pll(void)
{
	static const struct { uint32_t div, frac, settle; } k[] = { { 0xe, 0x2aaa8, 2400 }, { 0x24, 0x2aaa8, 960 }, { 0x1d, 0x15551, 1200 }, { 0x1b, 0x4ec4, 1300 },
		{ 0x12, 0x34b49, 1870 }, { 0x12, 0x15551, 1920 }, { 0x12, 0x26665, 2000 }, { 0x1b, 0x4ec4, 2600 } };
	uint32_t v, one = 1, hz = 176000000, x;
	if (bmi_reg_read(0xb2c, &v)) return -1;
	x = v >> 8 & 7;
	if (!quiet) printf("crystal %u\n", x);
	if (reg(0xaf4, 0x1fffff, k[x].frac | 1 << 18) || reg(0x1018, 0x7ff, k[x].settle) || reg(0x914, 7, 1) || bmi_write(0x404028, &one, 4) || reg(0x1014, 0, k[x].div | 1 << 18)) return -1;
	do if (bmi_reg_read(0x1244, &v)) return -1; while (v & 0x20);
	if (reg(0x1014, 1 << 16, 0)) return -1;
	do if (bmi_reg_read(0x1244, &v)) return -1; while (v & 0x20);
	return reg(0x820, 3, 1) || reg(0x1014, 1 << 18, 0) || bmi_write(0x404020, &one, 4) || bmi_write(0x404024, &hz, 4) ? -1 : 0;
}
static void *slurp(const char *f, uint32_t *n)
{
	FILE *i = fopen(f, "rb"); char *b;
	if (!i) { perror(f); return NULL; }
	fseek(i, 0, SEEK_END); *n = ftell(i); rewind(i);
	b = calloc(1, *n + 4); if (fread(b, 1, *n, i) != *n) perror(f);
	fclose(i); return b;
}
/* board data, OTP program, firmware (each may be "-"); stops before "done" */
int boot(const char *board, const char *otp, const char *fw)
{
	uint32_t v[2], n, a, r; void *b; double t = now();
	if (chip_cycle() || bmi_info(v)) return -1;
	if (pll()) return -1;
	if (hi_set(HI_HTC, 2) || hi_or(HI_OPTION, 1 << 9 | 2 << 12 | 1 << 3, 0) || hi_set(HI_BE, 0) || hi_set(HI_SWAP, 0) || hi_set(HI_DEVICE, 0x42)) return -1;
	if (strcmp(board, "-")) {
		if (!(b = slurp(board, &n))) return -1;
		if (bmi_read(HI + HI_BOARD, &a, 4) || bmi_write(a, b, n) || hi_set(HI_BOARD_OK, 1)) return -1;
		printf("board data: %u bytes at %#x\n", n, a); free(b);
	}
	if (strcmp(otp, "-")) {
		if (!(b = slurp(otp, &n))) return -1;
		if (bmi_lz(0x1234, b, n) || bmi_exec(0x1234, 0, &r, 5000)) return -1;	/* 0: only copies the calibration into the board data */
		printf("OTP program returned %#x\n", r); free(b);
	}
	if (strcmp(fw, "-")) {
		if (!(b = slurp(fw, &n)) || bmi_lz(0x1234, b, n)) return -1;
		free(b);
	}
	if (hi_set(HI_SERIAL, 0) || hi_set(HI_TXPIN, 19) || hi_set(HI_BLOCK, 256) || hi_set(HI_YIELD, 99) || hi_or(HI_ACS, 3, 4) || hi_or(HI_OPTION2, 0x400, 0)) return -1;
	printf("loaded in %.0f ms\n", (now() - t) * 1e3);
	return 0;
}
