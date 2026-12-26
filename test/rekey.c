/* SPDX-License-Identifier: MIT */
/* fw/rekey.c against OpenSSL: random messages of an access point that we make with OpenSSL, and what must be refused */
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/aes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../fw/rekey.h"
#include "../fw/ccmp.h"
#define CHECK(x) do { if (!(x)) { printf("wrong: %s, round %d\n", #x, round_); exit(1); } } while (0)
static int round_;
static void fill(uint8_t *p, int n) { while (n--) *p++ = rand() >> 7; }
static void cmac(const uint8_t *key, const uint8_t *m, size_t n, uint8_t *out) { size_t l = 16; CHECK(EVP_Q_mac(0, "CMAC", 0, "AES-128-CBC", 0, key, 16, m, n, out, 16, &l)); }
static void hmac(const uint8_t *key, const uint8_t *m, size_t n, uint8_t *out) { unsigned l = 20; CHECK(HMAC(EVP_sha1(), key, 16, m, n, out, &l)); }
static int wrap(const uint8_t *key, const uint8_t *in, int n, uint8_t *out)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int l, m;
	EVP_CIPHER_CTX_set_flags(c, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
	CHECK(EVP_EncryptInit_ex(c, EVP_aes_128_wrap(), 0, key, 0) && EVP_EncryptUpdate(c, out, &l, in, n) && EVP_EncryptFinal_ex(c, out + l, &m));
	EVP_CIPHER_CTX_free(c);
	return l + m;
}
int main(void)
{
	for (round_ = 0; round_ < 20000; round_++) {
		uint8_t key[16], m[400], a[20], b[20], back[400], in[16], out[32];
		struct aes k;
		int n = rand() % 300, l;
		fill(key, 16); fill(m, n); fill(in, 16);
		hmac(key, m, n, a); hmac_sha1(key, 16, m, n, b); CHECK(!memcmp(a, b, 20));
		cmac(key, m, n, a); aes_cmac(key, m, n, b); CHECK(!memcmp(a, b, 16));
		aes_key(&k, key); memcpy(out, in, 16); aes_block(&k, out); aes_unblock(&k, out); CHECK(!memcmp(in, out, 16));
		n = 16 + 8 * (rand() % 20); fill(back, n); l = wrap(key, back, n, m);
		uint8_t plain[400]; CHECK(l == n + 8 && aes_unwrap(key, m, l, plain) && !memcmp(plain, back, n));
		m[rand() % l] ^= 1 << rand() % 8; CHECK(!aes_unwrap(key, m, l, plain));

		/* message 1 of the handshake */
		struct rekey r; struct new_key got; uint8_t data[64] = { 0 }, answer[REKEY_ANSWER], gtk[16], check[20];
		int how = rand() % 3 == 0 ? 0 : 2 + rand() % 2, index = 1 + rand() % 2, with_other = rand() % 4 == 0, d = 24;
		fill(r.kck, 16); fill(r.kek, 16); r.replay = rand(); fill(gtk, 16);
		memcpy(data, (uint8_t[]){ 0xdd, 22, 0, 0x0f, 0xac, 1, index, 0 }, 8); memcpy(data + 8, gtk, 16);
		if (with_other) { memcpy(data + d, (uint8_t[]){ 0xdd, 28, 0, 0x0f, 0xac, 9, 4, 0 }, 8); fill(data + d + 8, 22); d += 30; }
		if (d % 8) data[d++] = 0xdd;
		while (d % 8) data[d++] = 0;
		memset(m, 0, sizeof m); l = wrap(r.kek, data, d, m + 99);
		m[0] = 2; m[1] = 3; m[2] = (95 + l) >> 8; m[3] = 95 + l; m[4] = 2; m[5] = 0x13; m[6] = 0x80 | how; m[8] = 16; m[98] = l;
		uint64_t next = r.replay + 1 + rand() % 3; for (int i = 0; i < 8; i++) m[9 + i] = next >> (56 - 8 * i);
		m[65] = 7; m[66] = 1; if (how == 2) hmac(r.kck, m, 99 + l, check); else cmac(r.kck, m, 99 + l, check); memcpy(m + 81, check, 16);
		int padding = rand() % 5; struct rekey before = r;
		if (with_other) { CHECK(rekey_message(&r, m, 99 + l + padding, &got, answer) == REKEY_HOST && r.replay == before.replay); continue; }
		CHECK(rekey_message(&r, m, 99 + l + padding, &got, answer) == REKEY_YES);
		CHECK(got.index == index && got.len == 16 && !memcmp(got.key, gtk, 16) && got.received == 0x107 && r.replay == next);
		uint8_t mine[16]; memcpy(mine, answer + 81, 16); memset(answer + 81, 0, 16);
		if (how == 2) hmac(r.kck, answer, 99, check); else cmac(r.kck, answer, 99, check);
		CHECK(!memcmp(mine, check, 16) && answer[1] == 3 && answer[3] == 95 && answer[5] == 3 && answer[6] == how && !memcmp(answer + 9, m + 9, 8));
		CHECK(rekey_message(&r, m, 99 + l, &got, answer) == REKEY_NO);			/* the same again */
		r = before; int bit = rand() % ((99 + l) * 8), at = bit / 8; m[at] ^= 1 << bit % 8;
		CHECK(rekey_message(&r, m, 99 + l, &got, answer) != REKEY_YES && r.replay == before.replay);
	}
	printf("%d group key handshakes as OpenSSL does it, changed ones refused\n", round_);
}
