/* SPDX-License-Identifier: MIT */
/* AES-128 (FIPS 197, encryption only) with one table made at the start, and CCMP on top of it. Words are big endian as in the standard. */
#include "ccmp.h"
static uint32_t table[256];
static uint8_t box[256];
static uint32_t ror(uint32_t x, uint32_t n) { return x >> n | x << (32 - n); }
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void make(void)
{
	uint8_t p = 1, q = 1;
	do {						/* p runs through all numbers but 0, q is its inverse */
		p ^= p << 1 ^ (p & 0x80 ? 0x1b : 0);
		q ^= q << 1; q ^= q << 2; q ^= q << 4; if (q & 0x80) q ^= 0x09;
		box[p] = q ^ (uint8_t)(q << 1 | q >> 7) ^ (uint8_t)(q << 2 | q >> 6) ^ (uint8_t)(q << 3 | q >> 5) ^ (uint8_t)(q << 4 | q >> 4) ^ 0x63;
	} while (p != 1);
	box[0] = 0x63;
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t s = box[i], d = (s << 1 ^ (s & 0x80 ? 0x11b : 0)) & 0xff;
		table[i] = d << 24 | s << 16 | s << 8 | (d ^ s);
	}
}
static uint32_t boxes(uint32_t x) { return (uint32_t)box[x >> 24] << 24 | box[x >> 16 & 0xff] << 16 | box[x >> 8 & 0xff] << 8 | box[x & 0xff]; }
void aes_key(struct aes *k, const uint8_t *key)
{
	uint32_t *w = k->round, power = 1;
	if (!box[0]) make();
	for (uint32_t i = 0; i < 4; i++) w[i] = be(key + 4 * i);
	for (uint32_t i = 4; i < 44; i++) {
		uint32_t t = w[i - 1];
		if (i % 4 == 0) { t = boxes(ror(t, 24)) ^ power << 24; power = (power << 1 ^ (power & 0x80 ? 0x11b : 0)) & 0xff; }
		w[i] = w[i - 4] ^ t;
	}
}
static void aes(const struct aes *k, uint32_t *b)
{
	const uint32_t *w = k->round, *t = table;
	uint32_t a = b[0] ^ w[0], c = b[1] ^ w[1], d = b[2] ^ w[2], e = b[3] ^ w[3];
	for (uint32_t r = 1; r < 10; r++) {
		w += 4;
#define MIX(x0, x1, x2, x3) (t[(x0) >> 24] ^ ror(t[(x1) >> 16 & 0xff], 8) ^ ror(t[(x2) >> 8 & 0xff], 16) ^ ror(t[(x3) & 0xff], 24))
		uint32_t f = MIX(a, c, d, e) ^ w[0], g = MIX(c, d, e, a) ^ w[1], h = MIX(d, e, a, c) ^ w[2], i = MIX(e, a, c, d) ^ w[3];
		a = f; c = g; d = h; e = i;
	}
	w += 4;
#define LAST(x0, x1, x2, x3) ((uint32_t)box[(x0) >> 24] << 24 | box[(x1) >> 16 & 0xff] << 16 | box[(x2) >> 8 & 0xff] << 8 | box[(x3) & 0xff])
	b[0] = LAST(a, c, d, e) ^ w[0]; b[1] = LAST(c, d, e, a) ^ w[1]; b[2] = LAST(d, e, a, c) ^ w[2]; b[3] = LAST(e, a, c, d) ^ w[3];
}
void aes_block(const struct aes *k, uint8_t *p)
{
	uint32_t b[4];
	for (uint32_t i = 0; i < 4; i++) b[i] = be(p + 4 * i);
	aes(k, b);
	for (uint32_t i = 0; i < 16; i++) p[i] = b[i / 4] >> (24 - 8 * (i % 4));
}
static uint8_t times2(uint8_t x) { return x << 1 ^ (x & 0x80 ? 0x1b : 0); }
/* the steps of the standard in reverse, byte by byte: only needed for a new key now and then */
void aes_unblock(const struct aes *k, uint8_t *p)
{
	uint8_t back[256], t[16];
	for (uint32_t i = 0; i < 256; i++) back[box[i]] = i;
	for (uint32_t r = 10;; r--) {
		for (uint32_t i = 0; i < 16; i++) p[i] ^= k->round[4 * r + i / 4] >> (24 - 8 * (i % 4));
		if (!r) return;
		if (r < 10) for (uint32_t c = 0; c < 16; c += 4) {				/* columns: multiplied by 14, 11, 13, 9 */
			uint8_t a[4], all = p[c] ^ p[c + 1] ^ p[c + 2] ^ p[c + 3], u = times2(times2(p[c] ^ p[c + 2])), v = times2(times2(p[c + 1] ^ p[c + 3])), w = times2(u ^ v);
			for (uint32_t i = 0; i < 4; i++) a[i] = p[c + i] ^ all ^ w ^ times2(p[c + i] ^ p[c + (i + 1) % 4]) ^ (i & 1 ? v : u);
			for (uint32_t i = 0; i < 4; i++) p[c + i] = a[i];
		}
		for (uint32_t i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = p[i];		/* rows */
		for (uint32_t i = 0; i < 16; i++) p[i] = back[t[i]];
	}
}
static uint8_t byte(const uint32_t *b, uint32_t i) { return b[i / 4] >> (24 - 8 * (i % 4)); }
static void flip(uint32_t *b, uint32_t i, uint32_t v) { b[i / 4] ^= v << (24 - 8 * (i % 4)); }
/* encrypts or decrypts, and calculates the check value of the plain text into mic */
static void ccm(const struct aes *k, uint8_t *f, uint32_t head, uint32_t len, int decrypt, uint8_t *mic)
{
	const uint8_t *h = f + head;
	uint8_t *p = f + head + CCMP_HEADER, aad[32];
	uint32_t data = (f[0] & 0x0c) == 8, four = (f[1] & 3) == 3, qos = data && f[0] & 0x80, n = 22, tid = 0, sum[4], first[4], count[4], stream[4];
	aad[0] = data ? f[0] & 0x8f : f[0]; aad[1] = (f[1] & 0xc7) | 0x40;		/* without retry, sleep and more */
	if (qos) aad[1] &= 0x7f;
	for (uint32_t i = 0; i < 18; i++) aad[2 + i] = f[4 + i];
	aad[20] = f[22] & 0x0f; aad[21] = 0;
	if (four) { for (uint32_t i = 0; i < 6; i++) aad[n++] = f[24 + i]; }
	if (qos) { tid = f[four ? 30 : 24] & 0x0f; aad[n++] = tid; aad[n++] = 0; }
	first[0] = tid << 16 | f[10] << 8 | f[11] | (data ? 0 : 1u << 20);
	first[1] = be(f + 12);
	first[2] = (uint32_t)h[7] << 24 | h[6] << 16 | h[5] << 8 | h[4];
	first[3] = (uint32_t)h[1] << 24 | h[0] << 16;
	for (uint32_t i = 0; i < 4; i++) { sum[i] = first[i]; count[i] = first[i]; }
	sum[0] |= 0x59u << 24; sum[3] |= len; aes(k, sum);
	flip(sum, 0, n >> 8); flip(sum, 1, n & 0xff);
	for (uint32_t i = 0; i < n; i++) { if ((i + 2) % 16 == 0) aes(k, sum); flip(sum, (i + 2) % 16, aad[i]); }
	aes(k, sum);
	count[0] |= 1u << 24;
	for (uint32_t at = 0, block = 1; at < len; at += 16, block++, p += 16) {
		uint32_t m = len - at < 16 ? len - at : 16;
		for (uint32_t i = 0; i < 4; i++) stream[i] = count[i];
		stream[3] |= block; aes(k, stream);
		if (m == 16 && !((uintptr_t)p & 3)) {
			for (uint32_t i = 0; i < 4; i++) {
				uint32_t *w = (uint32_t *)p + i, in = __builtin_bswap32(*w), o = in ^ stream[i];
				sum[i] ^= decrypt ? o : in; *w = __builtin_bswap32(o);
			}
		} else for (uint32_t i = 0; i < m; i++) { uint8_t in = p[i], o = in ^ byte(stream, i); flip(sum, i, decrypt ? o : in); p[i] = o; }
		aes(k, sum);
	}
	for (uint32_t i = 0; i < 4; i++) stream[i] = count[i];
	aes(k, stream);
	for (uint32_t i = 0; i < CCMP_MIC; i++) mic[i] = byte(sum, i) ^ byte(stream, i);
}
void ccmp_encrypt(const struct aes *k, uint8_t *f, uint32_t head, uint32_t len, uint64_t number, uint32_t index)
{
	uint8_t *h = f + head;
	uint32_t low = number, high = number >> 32;
	f[1] |= 0x40;
	h[0] = low; h[1] = low >> 8; h[2] = 0; h[3] = 0x20 | index << 6; h[4] = low >> 16; h[5] = low >> 24; h[6] = high; h[7] = high >> 8;
	ccm(k, f, head, len, 0, f + head + CCMP_HEADER + len);
}
int ccmp_decrypt(const struct aes *k, uint8_t *f, uint32_t head, uint32_t len)
{
	uint8_t mic[CCMP_MIC], different = 0;
	const uint8_t *sent = f + head + CCMP_HEADER + len;
	ccm(k, f, head, len, 1, mic);
	for (uint32_t i = 0; i < CCMP_MIC; i++) different |= mic[i] ^ sent[i];
	return !different;
}
uint64_t ccmp_number(const uint8_t *h) { return h[0] | h[1] << 8 | h[4] << 16 | (uint32_t)h[5] << 24 | (uint64_t)(h[6] | h[7] << 8) << 32; }
