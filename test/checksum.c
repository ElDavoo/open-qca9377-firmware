/* SPDX-License-Identifier: MIT */
/* checksum() of fw/station.c: like Linux with CHECKSUM_PARTIAL the field holds the sum of the pseudo header; afterwards the receiver's sum has to be 0xffff */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../out/test/checksum.h"
static uint32_t fold(uint32_t s) { while (s >> 16) s = (s & 0xffff) + (s >> 16); return s; }
static uint32_t add(const uint8_t *p, uint32_t n) { uint32_t s = 0; for (uint32_t i = 0; i < n; i++) s += i & 1 ? p[i] : p[i] << 8; return s; }
int main(void)
{
	for (int t = 0; t < 50000; t++) {
		uint8_t f[1600]; int six = rand() & 1, tcp = rand() & 1, head = six ? 40 : 20 + 4 * (rand() % 5), n = (tcp ? 20 : 8) + rand() % 1400, field;
		for (int i = 0; i < 1600; i++) f[i] = rand();
		uint8_t *ip = f + 8, *l4 = ip + head; f[6] = six ? 0x86 : 8; f[7] = six ? 0xdd : 0; field = tcp ? 16 : 6;
		if (six) { ip[0] = 0x60; ip[4] = n >> 8; ip[5] = n; ip[6] = tcp ? 6 : 17; } else { ip[0] = 0x40 | head / 4; ip[2] = (head + n) >> 8; ip[3] = head + n; ip[9] = tcp ? 6 : 17; }
		uint32_t pseudo = fold((six ? add(ip + 8, 32) : add(ip + 12, 8)) + (tcp ? 6 : 17) + n);
		l4[field] = pseudo >> 8; l4[field + 1] = pseudo;
		checksum(f, 8 + head + n + rand() % 3);
		if (fold(pseudo + add(l4, n)) != 0xffff) return printf("wrong: IPv%d %s %d bytes\n", six ? 6 : 4, tcp ? "TCP" : "UDP", n), 1;
	}
	printf("50000 packets with the right checksum\n"); return 0;
}
