/* SPDX-License-Identifier: MIT */
#ifndef RADIO_H
#define RADIO_H
#include "hw.h"
/* a channel as the ROM wants it */
struct channel {
	uint16_t freq, middle, middle2, pad;		/* MHz: primary channel, middle of the whole width */
	uint32_t mode;
	uint8_t power, gain, flags, limit;		/* what the law allows: dBm, dB of the antenna (what this board's antenna has more is subtracted); half dBm */
};
enum { MODE_11A = 0, MODE_11G = 1, MODE_11B = 2, MODE_HT20_5 = 4, MODE_HT20_2 = 5 };
void radio_allowed(uint32_t dbm, uint32_t gain);		/* what the law allows on the next channel, from the host */
uint32_t radio_power_wide(uint32_t rate, uint32_t width);
uint32_t radio_power(uint32_t rate);			/* half dBm; 0: must not send */
void radio_adapt(void);					/* again and again while receiving: thresholds against interference */
uint32_t radio_number(uint32_t mhz);			/* of the channel */
void radio_address(const uint8_t *own, const uint8_t *network, uint32_t number, const uint8_t *mask);
void radio_temperature(void);			/* every 2 seconds: corrects the transmit power */
uint32_t carrier_leak(void);
int radio_init(void);					/* 1: works */
uint32_t radio_channel(uint32_t freq);
/* mode as the host gives it: 1 11g, 5 HT with 20, 7 with 40 MHz; 0 11a, 4, 6, 8-10 the same and VHT at 5 GHz. middle: of the whole width */
uint32_t radio_tune_wide(uint32_t freq, uint32_t middle, uint32_t mode);
extern uint32_t radio_slower;			/* 0: usual, 1: 10 MHz instead of 20, 2: 5 MHz; from the next channel on */
uint32_t radio_mode_mhz(uint32_t mode);
extern uint32_t radio_used;
void radio_sleeps(void);
void radio_awake(void);
extern uint32_t radio_width;		/* 20, 40, 80 */
uint32_t radio_strength(uint32_t raw, uint32_t wide);	/* what the receiver says, as the host wants it: dB over -95 dBm; wide: 0-2: 20, 40, 80 MHz */
uint32_t radio_tune(uint32_t freq);	/* MHz; ready to receive afterwards */
uint32_t radio_calibrate(uint32_t what, uint32_t only);
uint32_t radio_offsets(uint32_t five);			/* offset.c: corrects the constant voltage of the receiver on this channel; 1: worked */
extern uint8_t radio_mac[8];
extern const uint32_t *radio_values[2];		/* 2.4 GHz, 5 GHz */
#endif
