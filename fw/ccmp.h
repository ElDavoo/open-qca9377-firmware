/* SPDX-License-Identifier: MIT */
#ifndef CCMP_H
#define CCMP_H
#include <stdint.h>
/* CCMP-128 of IEEE 802.11 (12.5.3), the encryption of WPA2: AES in counter mode, 8 bytes of check value */
enum { CCMP_HEADER = 8, CCMP_MIC = 8 };
struct aes { uint32_t round[44]; };
void aes_key(struct aes *k, const uint8_t *key);
void aes_block(const struct aes *k, uint8_t *block);			/* encrypts 16 bytes */
void aes_unblock(const struct aes *k, uint8_t *block);			/* decrypts them; slow */
/* frame: header of `head` bytes, 8 bytes of room, `len` bytes, 8 bytes of room. Writes the CCMP header (packet number, key index) and the check value */
void ccmp_encrypt(const struct aes *k, uint8_t *frame, uint32_t head, uint32_t len, uint64_t number, uint32_t index);
/* the same frame encrypted; 1: genuine, the contents are decrypted in place */
int ccmp_decrypt(const struct aes *k, uint8_t *frame, uint32_t head, uint32_t len);
uint64_t ccmp_number(const uint8_t *header);
#endif
