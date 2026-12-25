/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "../kmod/wifilab.h"
#include "chip.h"

enum { MBOX = 0x1000, HOST_INT = 0x800, INT_ENABLE = 0x828, COUNT_DEC = 0x840, CREDIT = 4 };
enum { DONE = 1, READ, WRITE, EXEC, START, REG_READ, REG_WRITE, INFO, LZ_START = 13, LZ_DATA };
static int fd = -1;
int quiet;

double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static int fail(const char *what, uint32_t a) { if (!quiet) fprintf(stderr, "%s %#x: %s\n", what, a, strerror(errno)); return -1; }
int chip_open(void) { return fd >= 0 ? 0 : (fd = open("/dev/wifilab", O_RDWR)) < 0 ? fail("open", 0) : 0; }
static int xfer(uint32_t a, const void *b, uint32_t n, int flags)
{
	struct wifilab_xfer x = { a, n, flags, 0, (uintptr_t)b };
	return ioctl(fd, WIFILAB_XFER, &x) ? fail(flags & 1 ? "SDIO write" : "SDIO read", a) : 0;
}
int sd_read(uint32_t a, void *b, uint32_t n, int fixed) { return xfer(a, b, n, fixed ? WIFILAB_FIXED : 0); }
int sd_write(uint32_t a, const void *b, uint32_t n, int fixed) { return xfer(a, b, n, WIFILAB_WRITE | (fixed ? WIFILAB_FIXED : 0)); }
int sd_func0(uint32_t a, int write, uint8_t *v)
{
	struct wifilab_byte b = { a, write, *v, { 0 } };
	if (ioctl(fd, WIFILAB_FUNC0, &b)) return fail("function 0", a);
	*v = b.val;
	return 0;
}
int chip_cycle(void)
{
	uint32_t off = 0;
	if (ioctl(fd, WIFILAB_CYCLE)) return fail("power cycle", 0);
	return sd_write(INT_ENABLE, &off, 4, 0);
}
int win_block(uint32_t a, void *b, uint32_t n, int write)
{
	for (uint32_t k; n; a += k, n -= k, b = (char *)b + k) {
		k = n < 4096 ? n : 4096;
		struct wifilab_xfer x = { a, k, write ? WIFILAB_WRITE : 0, 0, (uintptr_t)b };
		if (ioctl(fd, WIFILAB_WINDOW, &x)) return fail(write ? "window write" : "window read", a);
	}
	return 0;
}
int win_read(uint32_t a, uint32_t *v) { return win_block(a, v, 4, 0); }
int win_write(uint32_t a, uint32_t v) { return win_block(a, &v, 4, 1); }

/* Every command needs a credit: the ROM counts mailbox counter 4 up, reading its "decrement" address takes one. */
static int send(const void *b, uint32_t n)
{
	uint32_t c; double t = now();
	do {
		if (sd_read(COUNT_DEC + 4 * CREDIT, &c, 4, 0)) return -1;
		if (now() - t > 3) { errno = ETIMEDOUT; return fail("no credit from the loader", *(const uint32_t *)b); }
	} while (!(c & 0xff));
	return sd_write(MBOX, b, n, 0);
}
static int answer(void *b, uint32_t n, int ms)
{
	uint32_t s; double t = now();
	do {
		if (sd_read(HOST_INT, &s, 4, 0)) return -1;
		if (now() - t > ms * 1e-3) { errno = ETIMEDOUT; return fail("no answer from the loader", n); }
	} while (!(s & 1));
	return sd_read(MBOX, b, n, 0);
}
static int command(uint32_t id, uint32_t a, uint32_t b, int words) { uint32_t c[3] = { id, a, b }; return send(c, 4 * words); }

/* the answer to INFO starts with 0xffffffff on SDIO, then the length (12, itself included), version, type */
int bmi_info(uint32_t v[2])
{
	uint32_t w;
	if (command(INFO, 0, 0, 1) || answer(&w, 4, 3000)) return -1;
	if (w == 0xffffffff && answer(&w, 4, 3000)) return -1;
	if (w != 12) { errno = EPROTO; return fail("length of the target information", w); }
	return answer(v, 8, 3000);
}
int bmi_read(uint32_t a, void *b, uint32_t n)
{
	for (uint32_t k; n; a += k, n -= k, b = (char *)b + k) {
		k = n < 256 ? n : 256;
		if (command(READ, a, k, 3) || answer(b, k, 3000)) return -1;
	}
	return 0;
}
int bmi_write(uint32_t a, const void *b, uint32_t n)
{
	struct { uint32_t id, a, n; uint8_t d[244]; } c = { WRITE, 0, 0, { 0 } };
	for (uint32_t k; n; a += k, n -= k, b = (const char *)b + k) {
		k = n < sizeof(c.d) ? n : sizeof(c.d);
		memset(c.d, 0, sizeof(c.d)); memcpy(c.d, b, k);
		c.a = a; c.n = (k + 3) & ~3;
		if (send(&c, 12 + c.n)) return -1;
	}
	return 0;
}
int bmi_exec(uint32_t a, uint32_t param, uint32_t *ret, int ms) { return command(EXEC, a, param, 3) || answer(ret, 4, ms) ? -1 : 0; }
int bmi_reg_read(uint32_t a, uint32_t *v) { return command(REG_READ, a, 0, 2) || answer(v, 4, 3000) ? -1 : 0; }
int bmi_reg_write(uint32_t a, uint32_t v) { return command(REG_WRITE, a, v, 3); }
int bmi_start(uint32_t a) { return command(START, a, 0, 2); }
int bmi_done(void) { return command(DONE, 0, 0, 1); }
int bmi_lz(uint32_t a, const void *b, uint32_t n)
{
	struct { uint32_t id, n; uint8_t d[2040]; } c = { LZ_DATA, 0, { 0 } };
	if (command(LZ_START, a, 0, 2)) return -1;
	for (uint32_t k; n; n -= k, b = (const char *)b + k) {
		k = n < sizeof(c.d) ? n : sizeof(c.d);
		memset(c.d, 0, sizeof(c.d)); memcpy(c.d, b, k);
		c.n = (k + 3) & ~3;
		if (send(&c, 8 + c.n)) return -1;
	}
	return command(LZ_START, 0, 0, 2);
}
