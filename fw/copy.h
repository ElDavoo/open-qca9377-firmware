/* SPDX-License-Identifier: MIT */
/*
 * Copies whole words, so up to 3 bytes too many. `to` begins at a word, `from` anywhere: two words are shifted into one. It may read one word behind the last one.
 * Byte by byte this took a third of the processor's time when receiving at full speed
 */
#include <stdint.h>
__attribute__((no_sanitize("address"))) static void copy_words(uint8_t *to, const uint8_t *from, uint32_t len)
{
	uint32_t *d = (uint32_t *)to, by = ((uintptr_t)from & 3) * 8;
	const uint32_t *s = (const uint32_t *)((uintptr_t)from & ~(uintptr_t)3);
	uint32_t n = (len + 3) / 4, w = *s++;
	if (!by) { *d++ = w; while (--n) *d++ = *s++; return; }
	for (; n >= 4; n -= 4, d += 4, s += 4) {
		uint32_t a = s[0], b = s[1], c = s[2], e = s[3];
		d[0] = w >> by | a << (32 - by); d[1] = a >> by | b << (32 - by); d[2] = b >> by | c << (32 - by); d[3] = c >> by | e << (32 - by); w = e;
	}
	while (n--) { uint32_t a = *s++; *d++ = w >> by | a << (32 - by); w = a; }
}
