/* SPDX-License-Identifier: MIT */
/* fw/ccmp.c on the PC against OpenSSL: random frames of all kinds (with and without QoS, four addresses, management), all lengths */
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../fw/ccmp.h"
int main(void)
{
	int n = 0;
	srand(1);
	for (int t = 0; t < 20000; t++) {
		uint8_t key[16], f[1700] __attribute__((aligned(4))), was[1700], aad[32], nonce[13], want[1700]; struct aes k; int o, a = 22;
		int kind = rand() % 4, four = kind == 2, qos = kind == 1 || kind == 2, data = kind != 3, head = 24 + 6 * four + 2 * qos, len = t < 1600 ? t : rand() % 1600; uint64_t pn = (uint64_t)rand() << 20 ^ rand();
		for (int i = 0; i < 16; i++) key[i] = rand();
		for (int i = 0; i < (int)sizeof f; i++) f[i] = rand();
		f[0] = data ? 0x08 | (qos ? 0x80 : 0) | (rand() & 0x70 & (qos ? 0x00 : 0x00)) : 0xd0; f[1] = (f[1] & ~3) | (four ? 3 : data ? 1 + rand() % 2 : 0); pn &= 0xffffffffffffull;
		memcpy(was, f, sizeof f); aes_key(&k, key); ccmp_encrypt(&k, f, head, len, pn, t & 3);
		aad[0] = data ? was[0] & 0x8f : was[0]; aad[1] = (was[1] & (qos ? 0x47 : 0xc7)) | 0x40; memcpy(aad + 2, was + 4, 18); aad[20] = was[22] & 15; aad[21] = 0;
		if (four) { memcpy(aad + a, was + 24, 6); a += 6; }
		int tid = qos ? was[head - 2] & 15 : 0; if (qos) { aad[a++] = tid; aad[a++] = 0; }
		nonce[0] = tid | (data ? 0 : 0x10); memcpy(nonce + 1, was + 10, 6); for (int i = 0; i < 6; i++) nonce[7 + i] = pn >> 8 * (5 - i);
		EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); EVP_EncryptInit_ex(c, EVP_aes_128_ccm(), 0, 0, 0); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_SET_IVLEN, 13, 0); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_SET_TAG, 8, 0);
		EVP_EncryptInit_ex(c, 0, 0, key, nonce); EVP_EncryptUpdate(c, 0, &o, 0, len); EVP_EncryptUpdate(c, 0, &o, aad, a); EVP_EncryptUpdate(c, want, &o, was + head + 8, len); EVP_EncryptFinal_ex(c, want + o, &o); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_GET_TAG, 8, want + len); EVP_CIPHER_CTX_free(c);
		if (memcmp(want, f + head + 8, len + 8)) { printf("differs: kind %d, length %d\n", kind, len); return 1; }
		if (ccmp_number(f + head) != pn) return printf("number\n"), 1;
		if (!ccmp_decrypt(&k, f, head, len) || memcmp(f + head + 8, was + head + 8, len)) return printf("back: kind %d, length %d\n", kind, len), 1;
		ccmp_encrypt(&k, f, head, len, pn, 0); f[head + 8 + rand() % (len + 8)] ^= 1 << rand() % 8; if (ccmp_decrypt(&k, f, head, len)) return printf("forged frame accepted\n"), 1;
		n++;
	}
	printf("%d frames as OpenSSL does it, forged ones refused\n", n); return 0;
}
