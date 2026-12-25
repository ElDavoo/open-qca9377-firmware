/* SPDX-License-Identifier: MIT */
/* Access to a QCA9377 through /dev/wifilab: SDIO, boot loader commands (BMI), diagnostic window. See HARDWARE.md */
#ifndef CHIP_H
#define CHIP_H
#include <stddef.h>
#include <stdint.h>
extern int quiet;
int chip_open(void);
int chip_cycle(void);						/* power off and on, back in the ROM's boot loader */
int sd_read(uint32_t a, void *b, uint32_t n, int fixed);
int sd_write(uint32_t a, const void *b, uint32_t n, int fixed);
int sd_func0(uint32_t a, int write, uint8_t *v);
int win_read(uint32_t a, uint32_t *v);				/* diagnostic window: one word, works at any time */
int win_write(uint32_t a, uint32_t v);
int win_block(uint32_t a, void *b, uint32_t n, int write);	/* the same for a block, also while ath10k owns the chip */
int bmi_info(uint32_t v[2]);
int bmi_read(uint32_t a, void *b, uint32_t n);
int bmi_write(uint32_t a, const void *b, uint32_t n);
int bmi_exec(uint32_t a, uint32_t param, uint32_t *ret, int ms);
int bmi_reg_read(uint32_t a, uint32_t *v);
int bmi_reg_write(uint32_t a, uint32_t v);
int bmi_start(uint32_t a);					/* sets the entry point of the firmware */
int bmi_done(void);						/* leaves the loader and starts the firmware */
int bmi_lz(uint32_t a, const void *b, uint32_t n);		/* stream for the ROM's loader: compressed data or a SGMT image */
int boot(const char *board, const char *otp, const char *fw);	/* loads a firmware like ath10k, up to bmi_done() */
double now(void);
#endif
