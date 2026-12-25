/* SPDX-License-Identifier: MIT */
/* Shell for a QCA9377 behind /dev/wifilab. usage: wl COMMAND... (every argument is one command; "-" reads more from the input)
 * cycle                  power off and on: back in the ROM's loader       info                   version of the chip
 * peek ADDR [N]          read N words                                     poke ADDR WORD...      write words
 * reg ADDR [VALUE]       read or write a register                         exec ADDR [PARAM]      call a function, prints its result
 * load ADDR FILE         write a file into memory                         dump ADDR LENGTH FILE  read memory into a file
 * lz ADDR FILE           feed the ROM's image loader                      start ADDR             entry point of the firmware
 * done                   leave the loader, start the firmware             win ADDR [N]           read words through the window
 * boot BOARD OTP FW      load a firmware like the Linux driver ("-": skip)
 * winset ADDR WORD       write a word through the window                  wdump ADDR LENGTH FILE read through the window into a file
 * wload ADDR FILE        write a file through the window. win, winset, wdump, wload also work while ath10k owns the chip
 * io ADDR LENGTH         read SDIO function 1                             f0 ADDR [VALUE]        byte of SDIO function 0
 * call ADDR [ARG...]      call a function on the chip, needs our firmware (fw/monitor.c)
 * follow FILE SECONDS [N [SLOT...]]  read the call recorder; a function is muted after N calls, the SLOTs (or A-B) from the start
 * wait MS                                                                 try                    go on after errors */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "chip.h"
#include "../trace/trace.h"
static int keep;
static void show(uint32_t a, const uint32_t *w, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		if (i % 8 == 0) printf("%08x:", a + 4 * i);
		printf(" %08x%s", w[i], i % 8 == 7 || i == n - 1 ? "\n" : "");
	}
}
static void *slurp(const char *f, uint32_t *n)
{
	FILE *i = fopen(f, "rb"); char *b;
	if (!i) { perror(f); return NULL; }
	fseek(i, 0, SEEK_END); *n = ftell(i); rewind(i);
	b = calloc(1, *n + 4); if (fread(b, 1, *n, i) != *n) perror(f);
	fclose(i); return b;
}
static int save(const char *f, const void *b, uint32_t n)
{
	FILE *o = fopen(f, "wb");
	if (!o) { perror(f); return -1; }
	fwrite(b, 1, n, o); return fclose(o);
}
/* reads the ring of trace/trace.c for some seconds into a file: the functions behind the slots, then the records. Slots that come too often are muted */
static int follow(const char *f, uint32_t seconds, uint32_t most, char **mute, int mutes)
{
	static uint32_t ring[(LOG_END - LOG) / 4], seen[SLOTS], skip[SLOTS / 32]; struct ctl c; enum { W = (LOG_END - LOG) / 4 };
	double t = now(); FILE *o = fopen(f, "wb"); uint32_t total = 0, one = 1, muted = 0, most_waiting = 0;
	if (!o) { perror(f); return -1; }
	do { if (win_read(CTL, &c.magic)) usleep(300000); } while (c.magic != MAGIC && now() - t < 20);
	if (c.magic != MAGIC || win_block(CTL, &c, sizeof(c), 0)) { fprintf(stderr, "no recorder, %#x\n", c.magic); return -1; }
	fwrite(&c, 1, sizeof(c), o);
	for (int i = 0; i < mutes; i++) {
		char *e; uint32_t a = strtoul(mute[i], &e, 0), b = *e == '-' ? strtoul(e + 1, 0, 0) : a;
		for (; a <= b && a < SLOTS; a++) skip[a / 32] |= 1u << a % 32;
	}
	win_block(CTL + offsetof(struct ctl, skip), skip, sizeof(skip), 1); win_write(CTL + 12, one);
	for (t = now(); now() - t < seconds; ) {
		uint32_t h[5], n, at, k;
		if (win_block(CTL, h, sizeof(h), 0)) { usleep(20000); continue; }
		at = h[4]; n = h[1] - at;
		if (n > most_waiting) most_waiting = n;
		if (!n || n > W) { usleep(1000); continue; }
		for (uint32_t i = 0; i < n; i += k) {
			uint32_t p = (at + i) % W; k = n - i < W - p ? n - i : W - p;
			if (win_block(LOG + 4 * p, ring + i, 4 * k, 0)) goto lost;
		}
		win_write(CTL + 16, at + n); fwrite(ring, 4, n, o); total += n;
		for (uint32_t i = 0; i < n; i += k) {
			uint32_t kind = ring[i] >> 28, slot = ring[i] >> 16 & 0xfff;
			k = kind == CALL ? 6 : kind == RETURN ? 2 : 3;
			if (slot < SLOTS && ++seen[slot] == most) { skip[slot / 32] |= 1u << slot % 32; win_write(CTL + offsetof(struct ctl, skip) + slot / 32 * 4, skip[slot / 32]); printf("slot %u muted after %.1f s\n", slot, now() - t); muted++; }
		}
		continue;
lost:		usleep(20000);
	}
	win_block(CTL, &c, 20, 0); printf("%u words, %u lost records, %u slots muted, at most %u waiting\n", total, c.lost, muted, most_waiting);
	return fclose(o);
}
/* calls a function on the chip through fw/monitor.c */
static int call(char **v, int c)
{
	enum { M = 0x414800 }; uint32_t m[13], n, b[9] = { 0 }; double t = now();
	do { if (win_block(M, m, sizeof(m), 0)) return -1; if (m[0] != 0x600dca11) usleep(20000); } while (m[0] != 0x600dca11 && now() - t < 3);
	if (m[0] != 0x600dca11) { fprintf(stderr, "no monitor\n"); return -1; }
	for (int i = 0; i < c && i < 9; i++) b[i] = strtoul(v[i], 0, 0);
	n = m[1] + 1; t = now();
	if (win_block(M + 12, b, sizeof(b), 1) || win_write(M + 4, n)) return -1;
	do if (win_block(M, m, sizeof(m), 0)) return -1; while (m[2] != n && now() - t < 5);
	if (m[2] != n) { fprintf(stderr, "%#x does not return\n", b[0]); return -1; }
	printf("%#x(%s%s) = %#x (%d) after %.1f ms\n", b[0], c > 1 ? v[1] : "", c > 2 ? ", ..." : "", m[12], (int)m[12], (now() - t) * 1e3); return 0;
}
static int one(char *line)
{
	char *v[64]; int c = 0, r = -1; uint32_t a, n, w;
	for (char *q, *p = strtok_r(line, " \t\r\n", &q); p && c < 64; p = strtok_r(NULL, " \t\r\n", &q)) v[c++] = p;
	if (!c || v[0][0] == '#') return 0;
#define IS(s, m) (!strcmp(v[0], s) && c >= (m))
#define N(i) (c > (i) ? strtoul(v[i], 0, 0) : 0)
	a = N(1); n = c > 2 ? N(2) : 1;
	if (IS("cycle", 1)) return chip_cycle();
	if (IS("info", 1)) { uint32_t t[2]; if (!(r = bmi_info(t))) printf("version %#x type %#x\n", t[0], t[1]); return r; }
	if (IS("peek", 2) || IS("win", 2)) {
		uint32_t *b = calloc(n, 4);
		if (v[0][0] == 'p') r = bmi_read(a, b, 4 * n);
		else r = win_block(a, b, 4 * n, 0);
		if (!r) show(a, b, n);
		free(b); return r;
	}
	if (IS("poke", 3)) { uint32_t b[62]; for (int i = 2; i < c; i++) b[i - 2] = N(i); return bmi_write(a, b, 4 * (c - 2)); }
	if (IS("reg", 3)) return bmi_reg_write(a, n);
	if (IS("reg", 2)) { if (!(r = bmi_reg_read(a, &w))) printf("%08x: %08x\n", a, w); return r; }
	if (IS("exec", 2)) { double t = now(); if (!(r = bmi_exec(a, N(2), &w, 20000))) printf("%#x returned %#x (%d) after %.1f ms\n", a, w, (int)w, (now() - t) * 1e3); return r; }
	if (IS("load", 3) || IS("lz", 3)) {
		char *b = slurp(v[2], &n); double t = now();
		if (!b) return -1;
		r = v[0][1] == 'z' ? bmi_lz(a, b, n) : bmi_write(a, b, n);
		if (!r) printf("%u bytes in %.0f ms\n", n, (now() - t) * 1e3);
		free(b); return r;
	}
	if (IS("dump", 4) || IS("wdump", 4)) {
		char *b = calloc(1, n + 4); double t = now(); uint32_t k = 0;
		if (v[0][0] == 'd') for (r = 0; k < n && !r; k += r ? 0 : 256) r = bmi_read(a + k, b + k, n - k < 256 ? n - k : 256);
		else { r = win_block(a, b, (n + 3) & ~3, 0); k = r ? 0 : n; }
		if (k > n) k = n;
		printf("%#x of %#x bytes from %#x in %.0f ms\n", k, n, a, (now() - t) * 1e3);
		save(v[3], b, k); free(b); return r;
	}
	if (IS("follow", 3)) return follow(v[1], n, c > 3 ? N(3) : 4000, v + 4, c > 4 ? c - 4 : 0);
	if (IS("call", 2)) return call(v + 1, c - 1);
	if (IS("start", 2)) return bmi_start(a);
	if (IS("done", 1)) return bmi_done();
	if (IS("boot", 4)) return boot(v[1], v[2], v[3]);
	if (IS("wload", 3)) { char *b = slurp(v[2], &n); r = b ? win_block(a, b, (n + 3) & ~3, 1) : -1; free(b); return r; }
	if (IS("winset", 3)) return win_write(a, n);
	if (IS("io", 2)) { uint32_t *b = calloc(1, n + 4); if (!(r = sd_read(a, b, n, 0))) show(a, b, (n + 3) / 4); free(b); return r; }
	if (IS("f0", 2)) { uint8_t x = n; if (!(r = sd_func0(a, c > 2, &x))) printf("function 0 %#x: %02x\n", a, x); return r; }
	if (IS("wait", 2)) return usleep(a * 1000);
	if (IS("try", 1)) { keep = 1; return 0; }
	fprintf(stderr, "unknown command: %s\n", v[0]); return -1;
}
int main(int c, char **v)
{
	static char line[1 << 14];
	if (c < 2) { fprintf(stderr, "usage: wl COMMAND... (see wl.c)\n"); return 1; }
	if (chip_open()) return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int i = 1; i < c; i++) {
		if (strcmp(v[i], "-")) { snprintf(line, sizeof(line), "%s", v[i]); if (one(line) && !keep) { fprintf(stderr, "stopped at: %s\n", v[i]); return 1; } continue; }
		while (fgets(line, sizeof(line), stdin)) if (one(line) && !keep) return 1;
	}
	return 0;
}
