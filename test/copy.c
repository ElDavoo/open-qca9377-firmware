/* SPDX-License-Identifier: MIT */
/* copy_words() of fw/copy.h at all alignments and lengths up to 130, and one frame */
#include <stdio.h>
#include <string.h>
#include "../fw/copy.h"
int main(void)
{
	static uint32_t a[600], b[600];
	uint8_t *f = (uint8_t *)a, *t = (uint8_t *)b;
	int bad = 0, n = 0;

	for (int i = 0; i < 2400; i++) f[i] = i * 151 + (i >> 8);
	for (int at = 0; at < 4; at++)
		for (int len = 1; len < 1700; len = len < 130 ? len + 1 : len + 391) {
			memset(b, 0xee, sizeof(b));
			copy_words(t + 8, f + 16 + at, len);
			bad += memcmp(t + 8, f + 16 + at, len) || t[7] != 0xee || t[8 + (len + 3) / 4 * 4] != 0xee;
			n++;
		}
	printf("copying: %d of %d wrong\n", bad, n);
	return bad;
}
