/* SPDX-License-Identifier: MIT */
/* For the lab: the host calls any function on the chip through the diagnostic window ("wl call", lab/wl.c). It writes the function and its arguments,
 * then the number of the order; we write the result, then the same number. */
#include "fw.h"
struct monitor { uint32_t magic, order, done, function, arg[8], result; } monitor __attribute__((section(".data.first"))) = { .magic = 0x600dca11 };
void monitor_run(void)
{
	volatile struct monitor *m = &monitor;
	uint32_t n = m->order;
	barrier();
	if (n == m->done) return;
	m->result = ((uint32_t (*)(uint32_t, ...))m->function)(m->arg[0], m->arg[1], m->arg[2], m->arg[3], m->arg[4], m->arg[5], m->arg[6], m->arg[7]);
	barrier();
	m->done = n;
	barrier();
}
