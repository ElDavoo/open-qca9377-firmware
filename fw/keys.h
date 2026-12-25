/* SPDX-License-Identifier: MIT */
#ifndef KEYS_H
#define KEYS_H
#include <stdint.h>
#include "transmit.h"
/*
 * Where the hardware finds the key for a frame it receives: a table in memory, by the address of the sender, the number of the key and whether the frame is for a group. What it finds is
 * the same record that sending uses.
 */
void keys_start(void);						/* after each reset of the MAC */
void keys_set(const uint8_t *mac, uint32_t number, uint32_t group, const struct tx_record *record);	/* record 0: forget it */
const struct tx_record *keys_used(uint32_t place);			/* the record at the place that the hardware reports with a frame */
#endif
