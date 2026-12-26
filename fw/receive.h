/* SPDX-License-Identifier: MIT */
#ifndef RECEIVE_H
#define RECEIVE_H
#include "hw.h"
/* a received frame as the hardware writes it; the parts can be anywhere, we tell it the offsets. Their bits are the ones in ath10k's rx_desc.h */
struct rx {
	uint32_t attention;		/* bit 31: complete */
	uint32_t fragments;
	uint32_t frame_start[3];
	uint32_t packet_start[3];
	uint32_t packet_end[5];
	uint32_t frame_end;
	uint32_t radio_start[10];	/* signal strengths, rate */
	uint32_t radio_end[22];		/* time */
	uint8_t head[128];		/* a copy of the first bytes; control frames are only here */
	uint8_t data[1700];		/* the frame */
};
enum { RX_BUFFERS = 64 };
uint32_t receive_start(uint32_t filter);		/* after a reset of the radio; the filter is what goes to 0x1803c */
void receive_filter(uint32_t filter);
struct rx *receive_next(void);			/* the next frame or 0 */
uint32_t receive_waiting(void);			/* how many wait */
void receive_done(void);			/* gives it back */
void receive_stop(void);
#endif
