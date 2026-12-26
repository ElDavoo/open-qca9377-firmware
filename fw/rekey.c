/* SPDX-License-Identifier: MIT */
/* The group key handshake, see rekey.h, and what it needs: SHA-1 (FIPS 180), HMAC (RFC 2104), AES-CMAC (RFC 4493), AES key unwrap (RFC 3394) */
#include "rekey.h"
#include "ccmp.h"
static void copy(uint8_t *to, const uint8_t *from, uint32_t n) { while (n--) *to++ = *from++; }
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t rol(uint32_t x, uint32_t n) { return x << n | x >> (32 - n); }

struct sha1 { uint32_t h[5], len; uint8_t block[64]; };
static void sha1_block(struct sha1 *s)
{
	uint32_t w[16], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
	for (uint32_t i = 0; i < 80; i++) {
		uint32_t t;
		if (i < 16) t = w[i] = be(s->block + 4 * i);
		else t = w[i & 15] = rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
		t += rol(a, 5) + e + (i < 20 ? ((b & c) | (~b & d)) + 0x5a827999 : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1 : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdc : (b ^ c ^ d) + 0xca62c1d6);
		e = d; d = c; c = rol(b, 30); b = a; a = t;
	}
	s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void sha1_start(struct sha1 *s) { s->h[0] = 0x67452301; s->h[1] = 0xefcdab89; s->h[2] = 0x98badcfe; s->h[3] = 0x10325476; s->h[4] = 0xc3d2e1f0; s->len = 0; }
static void sha1_add(struct sha1 *s, const uint8_t *m, uint32_t len) { while (len--) { s->block[s->len++ & 63] = *m++; if (!(s->len & 63)) sha1_block(s); } }
static void sha1_end(struct sha1 *s, uint8_t *out)
{
	uint32_t bits = s->len * 8;
	uint8_t b = 0x80;
	do { sha1_add(s, &b, 1); b = 0; } while ((s->len & 63) != 56);
	for (uint32_t i = 0; i < 4; i++) sha1_add(s, &b, 1);			/* the upper half of the length */
	for (uint32_t i = 0; i < 4; i++) { b = bits >> (24 - 8 * i); sha1_add(s, &b, 1); }
	for (uint32_t i = 0; i < 20; i++) out[i] = s->h[i / 4] >> (24 - 8 * (i % 4));
}
void hmac_sha1(const uint8_t *key, uint32_t key_len, const uint8_t *m, uint32_t len, uint8_t *out)
{
	struct sha1 s;
	uint8_t pad[64];
	for (uint32_t i = 0; i < 64; i++) pad[i] = (i < key_len ? key[i] : 0) ^ 0x36;
	sha1_start(&s); sha1_add(&s, pad, 64); sha1_add(&s, m, len); sha1_end(&s, out);
	for (uint32_t i = 0; i < 64; i++) pad[i] ^= 0x36 ^ 0x5c;
	sha1_start(&s); sha1_add(&s, pad, 64); sha1_add(&s, out, 20); sha1_end(&s, out);
}
static void twice(uint8_t *b) { uint32_t top = b[0] >> 7; for (uint32_t i = 0; i < 15; i++) b[i] = b[i] << 1 | b[i + 1] >> 7; b[15] = b[15] << 1 ^ (top ? 0x87 : 0); }
void aes_cmac(const uint8_t *key, const uint8_t *m, uint32_t len, uint8_t *out)
{
	struct aes k;
	uint8_t last[16] = { 0 };
	uint32_t blocks = len ? (len - 1) / 16 : 0, rest = len - 16 * blocks;
	aes_key(&k, key);
	aes_block(&k, last); twice(last);
	if (rest < 16) { twice(last); last[rest] ^= 0x80; }
	for (uint32_t i = 0; i < rest; i++) last[i] ^= m[16 * blocks + i];
	for (uint32_t i = 0; i < 16; i++) out[i] = 0;
	for (uint32_t b = 0; b <= blocks; b++) { for (uint32_t i = 0; i < 16; i++) out[i] ^= b < blocks ? m[16 * b + i] : last[i]; aes_block(&k, out); }
}
uint32_t aes_unwrap(const uint8_t *key, const uint8_t *in, uint32_t len, uint8_t *out)
{
	struct aes k;
	uint8_t b[16], a[8], bad = 0;
	uint32_t n = len / 8 - 1;
	if (len < 24 || len % 8) return 0;
	aes_key(&k, key);
	copy(a, in, 8); copy(out, in + 8, 8 * n);
	for (uint32_t t = 6 * n; t; t--) {
		uint8_t *r = out + 8 * ((t - 1) % n);
		copy(b, a, 8); copy(b + 8, r, 8);
		b[7] ^= t; b[6] ^= t >> 8;
		aes_unblock(&k, b);
		copy(a, b, 8); copy(r, b + 8, 8);
	}
	for (uint32_t i = 0; i < 8; i++) bad |= a[i] ^ 0xa6;
	return !bad;
}
/* 0 version, 1 type, 2 length; 4 kind, 5 what, 7 length of the key, 9 replay counter, 17 nonce, 49 iv, 65 counter of the frames, 73 reserved, 81 check value, 97 length of the data, 99 data */
enum { TYPE_KEY = 3, KIND_RSN = 2, AT_WHAT = 5, AT_REPLAY = 9, AT_COUNTER = 65, AT_CHECK = 81, AT_DATA = 99, DATA_MOST = 256 };
enum { HOW = 7, PAIRWISE = 1 << 3, ANSWER_ME = 1 << 7, CHECKED = 1 << 8, SECURE = 1 << 9, TROUBLE = 1 << 10, REQUEST = 1 << 11, HIDDEN = 1 << 12 };
static void check_value(const struct rekey *r, uint32_t how, const uint8_t *m, uint32_t len, uint8_t *out) { if (how == 2) hmac_sha1(r->kck, 16, m, len, out); else aes_cmac(r->kck, m, len, out); }
uint32_t rekey_message(struct rekey *r, const uint8_t *m, uint32_t len, struct new_key *new_key, uint8_t *answer)
{
	uint8_t whole[AT_DATA + DATA_MOST], data[DATA_MOST], check[20], bad = 0;
	uint32_t what, how, bytes, all, found = 0, more = 0;
	uint64_t replay = 0;
	if (len < AT_DATA || m[1] != TYPE_KEY || m[4] != KIND_RSN) return REKEY_NO;
	what = m[AT_WHAT] << 8 | m[AT_WHAT + 1]; how = what & HOW; bytes = m[97] << 8 | m[98]; all = 4 + (m[2] << 8 | m[3]);
	if ((what & (PAIRWISE | ANSWER_ME | CHECKED | SECURE | TROUBLE | REQUEST | HIDDEN)) != (ANSWER_ME | CHECKED | SECURE | HIDDEN)) return REKEY_HOST;	/* something else, e.g. new keys for both of us */
	if (how == 1 || how > 3) return REKEY_HOST;
	if (all > len || all != AT_DATA + bytes || bytes > DATA_MOST) return REKEY_NO;
	for (uint32_t i = 0; i < 8; i++) replay = replay << 8 | m[AT_REPLAY + i];
	if (replay <= r->replay) return REKEY_NO;
	for (uint32_t i = 0; i < all; i++) whole[i] = i >= AT_CHECK && i < AT_CHECK + 16 ? 0 : m[i];
	check_value(r, how, whole, all, check);
	for (uint32_t i = 0; i < 16; i++) bad |= check[i] ^ m[AT_CHECK + i];
	if (bad || !aes_unwrap(r->kek, m + AT_DATA, bytes, data)) return REKEY_NO;
	/* elements: 0xdd, length, 00-0f-ac, kind 1: number of the key, 0, key; padding 0xdd 0 */
	for (uint32_t i = 0, end = bytes - 8; i + 2 <= end && data[i + 1] && i + 2 + data[i + 1] <= end; i += 2 + data[i + 1]) {
		const uint8_t *e = data + i;
		if (e[0] != 0xdd || e[1] < 6 || e[2] || e[3] != 0x0f || e[4] != 0xac) continue;
		if (e[5] != 1) { more = 1; continue; }			/* 9: the key for management frames to everybody, which Linux checks itself */
		if (e[1] != 6 + 16) return REKEY_HOST;
		new_key->index = e[6] & 3; new_key->len = 16; copy(new_key->key, e + 8, 16);
		new_key->received = 0;
		for (uint32_t k = 6; k--;) new_key->received = new_key->received << 8 | m[AT_COUNTER + k];
		found = 1;
	}
	if (!found || more) return REKEY_HOST;
	r->replay = replay;
	for (uint32_t i = 0; i < REKEY_ANSWER; i++) answer[i] = 0;
	what = how | CHECKED | SECURE;
	answer[0] = m[0]; answer[1] = TYPE_KEY; answer[3] = REKEY_ANSWER - 4; answer[4] = KIND_RSN; answer[AT_WHAT] = what >> 8; answer[AT_WHAT + 1] = what;
	copy(answer + AT_REPLAY, m + AT_REPLAY, 8);
	check_value(r, how, answer, REKEY_ANSWER, check);
	copy(answer + AT_CHECK, check, 16);
	return REKEY_YES;
}
