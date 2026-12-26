/* SPDX-License-Identifier: ISC */
#ifndef BLUETOOTH_H
#define BLUETOOTH_H
#include "hw.h"
uint32_t bluetooth_share(uint32_t band);	/* after a reset of the radio, 0: 2.4 GHz, 1: 5 GHz. Results: BT_* */
uint32_t bluetooth_flags(uint32_t band);
void bluetooth_band(uint32_t band);		/* after each change of the channel */
uint32_t bluetooth_active(void);
void bluetooth_divide(uint32_t waiting);		/* whose part of the time is it? waiting: something is with the hardware */
void bluetooth_run(void);			/* called again and again by the main loop: answers Bluetooth */
enum { BT_SENT = 1, BT_AWAKE = 2, BT_AMPLIFIER = 4, BT_LINE = 8 };
#endif
