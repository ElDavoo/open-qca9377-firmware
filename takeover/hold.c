/* SPDX-License-Identifier: MIT */
/* Takes the processor away from a running firmware: its address goes into a function table (scripts/takeover). Interrupts and DMA of the receiver and the
 * transmitter off, the radio stays as it was. Then it waits until the host has loaded another program and written its start address. */
#include "../fw/hw.h"
enum { HELD = 0xa03000, GO = 0xa03004, STACK = 0x417fc0, DIAG = 0x18048, NO_RECEIVE = 1 << 5, RING_ON = 0x102c0, QUEUE_OFF = 0x10880 };
/* so many nested calls that all register windows of the old program lie on its own stack */
static __attribute__((noinline)) uint32_t spill(uint32_t n) { uint32_t r = n ? spill(n - 1) : 0; __asm__ volatile("" : "+a"(r)); return r + 1; }
__attribute__((section(".text.start"))) void start(void)
{
	irq_off();
	spill(16);
	put(QUEUE_OFF, 0x3ff);
	put(DIAG, get(DIAG) | NO_RECEIVE);
	for (uint32_t i = 0; i < 3; i++) put(RING_ON + 4 * i, 0);
	for (uint32_t i = 0; i < 4; i++) { put(MBOX_TX_CTL(i), 1); put(MBOX_RX_CTL(i), 1); }		/* stop: or messages of the host land in our memory */
	put(MBOX_INT_ENABLE, 0);
	put(HELD, 1);
	while (!get(GO)) ;
	put(STACK - 12, STACK + 32);		/* where the window overflow handler looks for the stack of the caller */
	uint32_t go = get(GO), base = 0, one = 1;
	__asm__ volatile("isync; rsr %1, windowbase; ssl %1; sll %1, %2; wsr %1, windowstart; rsync; mov a1, %3; callx8 %0"
		:: "a"(go), "a"(base), "a"(one), "a"(STACK) : "a8", "a9", "a10", "a11", "a12", "a13", "a14", "a15");
	__builtin_unreachable();
}
