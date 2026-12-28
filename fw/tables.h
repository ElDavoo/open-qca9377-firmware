/* SPDX-License-Identifier: MIT */
#ifndef TABLES_H
#define TABLES_H
#include <stdint.h>
/*
 * The settings of the radio's registers, made from the closed firmware of the device by scripts/tables.py: they are the vendor's and not in this repository. The ROM has the same tables
 * for an earlier revision of the chip, and a list at 0x413640 that says which one is in which place; it loads them in this order.
 */
enum { TABLE_PLAIN = 0, TABLE_WIDTHS = 1, TABLE_BANDS = 2 };	/* a row: register and value; ... and values for 2.4 GHz 20, 40, 5 GHz 20, 40, 80 MHz; ... and values for 2.4 GHz, 5 GHz */
enum { ANY_TYPE = 0xff };
struct table { uint8_t place, kind, type; uint16_t rows; const uint32_t *row; };	/* type: only for boards with this kind of receiver (places 6, 10) or transmitter (8, 9, 11) */
extern const struct table tables[];			/* rows = 0 ends it */
enum { CHANNEL_REGISTERS = 9, CHANNEL_COLUMNS = 26 };	/* 5 GHz: a register, then its value for every 50 MHz from 4800 on */
extern const uint32_t channel_values[CHANNEL_REGISTERS][CHANNEL_COLUMNS], channel_gain[2][CHANNEL_COLUMNS];	/* gain: for transmitter type 0, 1 */
/* registers that MAC and radio lose without power: consecutive ones, list as in fw/keep.c. count = 0 ends it */
struct kept { uint32_t from; uint16_t count, list; };
enum { KEPT_MOST = 800 };
extern const struct kept kept_registers[];
struct channel;
void tables_load(const struct channel *c, uint32_t how);	/* in place of the ROM's 0x93c86c */
extern uint32_t tables_rom;				/* a bit for each place where the ROM's old table is used instead */
#endif
