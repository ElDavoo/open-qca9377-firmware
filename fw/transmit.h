/* SPDX-License-Identifier: MIT */
#ifndef TRANSMIT_H
#define TRANSMIT_H
#include <stdint.h>
/* Rates as the hardware wants them: kind << 6 | number. */
enum { RATE_1M = 0x43, RATE_2M = 0x42, RATE_5M = 0x41, RATE_11M = 0x40, RATE_6M = 0x03, RATE_9M = 0x07, RATE_12M = 0x02, RATE_18M = 0x06, RATE_24M = 0x01, RATE_36M = 0x05, RATE_48M = 0x00, RATE_54M = 0x04 };
struct tx_rate {
	uint32_t time;			/* half dB << 20 | antennas << 16 | microseconds on the air */
	uint32_t rate;			/* rate << 24 */
	uint32_t length;		/* symbols (OFDM) << 20 | bytes with checksum */
	uint32_t kind;			/* 0x10000 | 1: OFDM */
};
struct tx {				/* 64 words, read by the hardware */
	uint32_t list;			/* address of the first struct tx_part, which points to a struct tx_piece, which points to the bytes */
	uint32_t key_record;		/* struct tx_record */
	uint32_t queue;			/* widest channel (0-2: 20, 40, 80 MHz) << 16 | queue << 12 | number */
	uint32_t frames[2];		/* which numbers behind the first one are in it, a bit for each */
	uint32_t packet[2], w7[2], frames_too[2], w11[2];	/* packet: number for the encryption, 48 bits */
	uint32_t power;			/* half dB << 26 | nobody answers << 16 | an answer is expected << 5 */
	uint32_t type;			/* frame control << 16 | 0x8000 */
	uint32_t key;			/* ffff0000: none */
	uint32_t w16, w17, w18, w19;
	uint32_t tries;			/* series: 0 attempts << 16, 1 attempts << 20, channel widths 0 << 24, 1 << 28 (bits: 20, 40, 80, 160 MHz) */
	struct tx_rate series[2][4];	/* first one, then the other; for each width */
	uint32_t report;		/* where the hardware writes what became of it: struct tx_report. 0 here ends in a bus error */
	uint32_t w54;			/* 0x80000000 */
	uint32_t w55;			/* 8 */
	uint32_t w56[8];
};
struct tx_report { uint32_t w0[27], status, w28[4]; };		/* status: bit 31: done, 16-19: result, 0 = sent */
enum { KEY_CCMP = 6, KEY_OPEN = 7 };
/* bytes: as on the air, without the checksum; kind: 0x0c03 as it is, 0x0413: a frame without the fields for traffic class and encryption, which the hardware adds */
struct tx_part { uint32_t piece, next, length, w3, w4; };	/* one frame; length: 0x0c03 << 16 | bytes; next: the next frame that is sent in one go */
struct tx_piece { uint32_t data, length, next, w3; };		/* where its bytes are, at any address */
void transmit_start(void);
struct access { uint16_t least, most; uint8_t pause; uint16_t longest; };	/* random wait: up to least, after failures up to most slots, behind a pause of so many; longest transmission (us), 0: any. All 0: the usual */
void transmit_access(const struct access *a);		/* for what is sent from now on */
uint32_t transmit_heard(void);					/* after transmit_with(): somebody acknowledged */
uint32_t transmit(const void *frame, uint32_t len, uint32_t rate, uint32_t *acknowledged);	/* waits; the number of attempts, 0: not sent */
enum { RATE_HT = 0x80, RATE_VHT = 0xc0, RATE_SHORT = 0x100, RATE_LDPC = 0x200 };	/* | MCS; short guard interval; error correction, if the other side can do it */
enum { WIDTH_20, WIDTH_40, WIDTH_80, WIDTHS };
/* First rate[0] so often, then rate[1]. The hardware sends as wide as the channel is free at that moment, up to width */
struct tx_plan { uint16_t rate[2]; uint8_t tries[2], width, less[2]; };	/* less: so many half dB below what is allowed */
static inline uint32_t is_vht(uint32_t rate) { return (rate & 0xc0) == RATE_VHT; }
/*
 * What the hardware encrypts. The frame in memory has a header of 24 bytes and no room for anything; the hardware adds the field for the traffic class, header and check value of CCMP.
 * The packet number is the one of the first frame, those of a bundle follow like their sequence numbers.
 */
struct tx_record { uint32_t kind; uint8_t to[6], from[6]; uint8_t key[16]; uint32_t w8[6]; };	/* 14 words; kind: KEY_... << 16 */
struct tx_secret { const struct tx_record *record; uint64_t number; uint32_t tid; };
enum { TX_SECRET_ADDS = 2 + 8 + 8, TX_MOST = 64, TX_LONGEST = 3900 };
struct tx_frame { uint8_t *data; uint32_t len; };
void transmit_begin(const void *frame, uint32_t len, const struct tx_plan *plan, uint32_t power, const struct tx_secret *secret);	/* power 0: what is allowed for each rate */
/* Several frames in one go, only encrypted ones and only after the other side agreed: numbers from the first one's on, at most 63 behind it, in this order */
void transmit_bundle(const struct tx_frame *frame, uint32_t n, const struct tx_plan *plan, const struct tx_secret *secret);
uint32_t bundle_bytes(uint32_t len);				/* what a frame takes up in a bundle */
uint32_t transmit_arrived(uint32_t number);			/* after a bundle: did the frame with this number arrive? */
uint32_t transmit_carried(uint32_t attempt, uint32_t n);	/* after a bundle: so many of the n frames were on the air; narrower than planned means fewer */
extern struct transmit_stuck { uint32_t n, row, soon, again; } transmit_stuck;	/* transmissions that never ended, in a row; soon: do not wait long for it; how often the radio was started again */
uint32_t transmit_done(uint32_t *acknowledged);			/* 0: still at it; else attempts + 1 */
uint32_t transmit_with(const void *frame, uint32_t len, uint32_t rate, uint32_t power);	/* for the lab, waits: half dB; the status, 0: never finished */
/* Beacons have their own queue, which the hardware opens when the time has come (timers: ap.c) */
void transmit_beacon_start(void), transmit_beacon_stop(void);
void transmit_beacon(const uint8_t *frame, uint32_t len, uint32_t rate);
uint32_t transmit_beacon_done(void);
uint32_t bits_per_symbol(uint32_t rate, uint32_t width);		/* HT and VHT, one stream; 0: does not exist */
uint32_t on_air(uint32_t rate, uint32_t width, uint32_t bytes, uint32_t *symbols);	/* the same with channels of 5 and 10 MHz */
uint32_t airtime(uint32_t rate, uint32_t width, uint32_t bytes, uint32_t *symbols);
#endif
