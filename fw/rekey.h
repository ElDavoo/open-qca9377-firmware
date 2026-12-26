/* SPDX-License-Identifier: MIT */
#ifndef REKEY_H
#define REKEY_H
#include <stdint.h>
/*
 * The access point changes the key for everybody now and then and tells each station with an EAPOL-Key frame (IEEE 802.11, 12.7.7: group key handshake). If the host sleeps, the
 * firmware answers. kck: proves who wrote a message, kek: hides the new key.
 */
struct rekey { uint8_t kck[16], kek[16]; uint64_t replay; };
struct new_key { uint8_t index, len, key[32]; uint64_t received; };
enum { REKEY_ANSWER = 99, REKEY_NO = 0, REKEY_YES, REKEY_HOST };	/* not genuine: ignore; done, the answer is written; genuine, but more than we can do */
/* m: the message from the version byte on. answer: room for REKEY_ANSWER bytes */
uint32_t rekey_message(struct rekey *r, const uint8_t *m, uint32_t len, struct new_key *new_key, uint8_t *answer);
void hmac_sha1(const uint8_t *key, uint32_t key_len, const uint8_t *m, uint32_t len, uint8_t *out);	/* key up to 64 bytes, out: 20 */
void aes_cmac(const uint8_t *key, const uint8_t *m, uint32_t len, uint8_t *out);
uint32_t aes_unwrap(const uint8_t *key, const uint8_t *in, uint32_t len, uint8_t *out);			/* RFC 3394; out: 8 bytes less; 1: genuine */
#endif
