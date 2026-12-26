// SPDX-License-Identifier: MIT
/* The small program that the host runs before the firmware ("otp"): puts the calibration of this very chip into the board data.
 * It only reads the one-time memory. The closed one writes it as well, if the board data say so. */
#include "hw.h"
#include "otp.h"

enum { READER = 0x404580, REVISION = 0x8f0, WHICH_BOARD = 16, UNREADABLE = 3, BOARD_NUMBER = 41 };
uint8_t *rom_board(void);

static uint8_t otp[OTP_BYTES + 16];

__attribute__((section(".text.start"))) uint32_t start(uint32_t parameter)
{
	uint32_t (*read)(uint32_t from, uint8_t *to, uint32_t len) = *(void **)(get(READER) + 12);	/* the ROM's, takes the copy that the ROM has made */
	uint8_t *board;
	if (!read || read(0, otp, sizeof otp)) return UNREADABLE;
	if (parameter == WHICH_BOARD) return (otp[BOARD_NUMBER] | otp[BOARD_NUMBER + 1] << 8) << 8;
	board = rom_board();
	if (!board) return 1;
	otp_calibrate(board, otp);
	if (get(REVISION) >> 18 == 14) board[0x24] = 17;
	return otp[OTP_BYTES] ? 2 : 0;				/* 2: there are changes of the board data, which we do not know how to unpack */
}
