/* SPDX-License-Identifier: MIT */
#ifndef OTP_H
#define OTP_H
#include <stdint.h>
enum { OTP_BYTES = 0x200 };			/* the first bank; changes of the board data would begin behind it */
/* puts the calibration of this chip into the board data; returns what there was: 1 crystal, 2 thermometer */
uint32_t otp_calibrate(uint8_t *board, const uint8_t *otp);
#endif
