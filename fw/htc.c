/* SPDX-License-Identifier: MIT */
/* HTC, the layer that connects the host's services: "ready", connecting, "setup complete", then messages with an 8 byte header:
 * endpoint, flags, u16 length, then: from the host 2 unused bytes and u16 number; to the host length of the trailer, u8 number, 2 unused bytes.
 * The trailer at the end of a message gives back credits: the host may only send as many commands as it has credits. */
#include "fw.h"
enum { READY = 1, CONNECT, CONNECTED, SETUP = 5, SUSPENDED, CREDITS = 3, REC_CREDIT = 1, HAS_TRAILER = 2 };
enum { SVC_WMI = 0x100, SVC_HTT = 0x300 };
static uint8_t number;
static uint32_t owed;						/* credits of the WMI endpoint to give back */

static uint8_t *now;						/* the message that is being written */

uint8_t *htc_room(void)
{
	now = mbox_room();
	rom_memset(now, 0, 64);
	return now + 8;
}
void htc_send(uint32_t ep, uint32_t len)
{
	uint8_t *t = now + 8 + len;
	now[0] = ep;
	if (owed) {
		put32(t, REC_CREDIT | 4 << 8);
		put32(t + 4, EP_WMI | owed << 8);
		owed = 0;
		now[1] = HAS_TRAILER;
		now[4] = 8;
		len += 8;
	}
	put16(now + 2, len);
	now[5] = number++;
	mbox_send(8 + len);
}
static void credit(void)					/* a command is finished */
{
	owed++;
	htc_room();
	htc_send(EP_CONTROL, 0);
}
void htc_ready(void)
{
	uint8_t *m = htc_room();
	put16(m, READY);
	put16(m + 2, CREDITS);
	put16(m + 4, HTC_ROOM);
	m[6] = 22;						/* endpoints */
	m[8] = 1;						/* version 2.1 */
	m[9] = 16;						/* messages in a bundle */
	htc_send(EP_CONTROL, 12);
}
/* the driver switches us off now; without this it waits a second */
void htc_suspended(void)
{
	uint8_t *m = htc_room();
	put16(m, SUSPENDED);
	htc_send(EP_CONTROL, 4);
}
static void connect(uint32_t service)
{
	uint8_t *m = htc_room();
	uint32_t ep = service == SVC_WMI ? EP_WMI : service == SVC_HTT ? EP_HTT : 0;
	put16(m, CONNECTED);
	put16(m + 2, service);
	m[4] = ep ? 0 : 1;					/* 1: no such service */
	m[5] = ep;
	put16(m + 6, ep == EP_HTT ? 2000 : HTC_ROOM - 8);
	htc_send(EP_CONTROL, 12);
}
uint32_t htc_garbled;
/* 1: the message is a frame that is still needed; who sends it calls mbox_done() */
uint32_t htc_receive(uint8_t *m, uint32_t len, uint32_t number)
{
	uint32_t n;
	if (len < 8 || (n = get16(m + 2)) > len - 8) { note('b' << 8 | 'h', get32(m), len); htc_garbled++; return 0; }
	switch (m[0]) {
	case EP_CONTROL:
		if (get16(m + 8) == CONNECT) connect(get16(m + 10));
		if (get16(m + 8) == SETUP) { mbox_bundles = 1; htt_ready(); wmi_ready(); }
		break;
	case EP_HTT:
		return htt_receive(m + 8, n, number);
	case EP_WMI:
		wmi_receive(m + 8, n);
		credit();
		break;
	}
	return 0;
}
