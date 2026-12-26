// SPDX-License-Identifier: GPL-2.0
/* Watches the pin of the Exynos 7870 that the Wi-Fi chip wakes it with (gpa2-2) for `ms` milliseconds, tells what it saw in the kernel's log, and is not loaded afterwards */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
static int ms = 200;
module_param(ms, int, 0);
static int __init hostpin_init(void)
{
	void __iomem *r = ioremap(0x139f0000, 0x1000);
	u32 last, now, changes = 0, low = 0, n = 0;

	if (!r)
		return -ENOMEM;
	last = readl(r + 0x84) >> 2 & 1;
	pr_info("hostpin: level %u, function %x, pull %x, edge %x, masked %u, pending %u\n", last, readl(r + 0x80) >> 8 & 0xf, readl(r + 0x88) >> 4 & 0xf,
		readl(r + 0xe08) >> 8 & 7, readl(r + 0xf08) >> 2 & 1, readl(r + 0xf48) >> 2 & 1);
	for (n = 0; n < ms * 20; n++) {
		now = readl(r + 0x84) >> 2 & 1;
		changes += now != last;
		low += !now;
		last = now;
		udelay(50);
		if (!(n % 1000))
			cond_resched();
	}
	pr_info("hostpin: %u changes, low %u of %u, pending %u\n", changes, low, n, readl(r + 0xf48) >> 2 & 1);
	iounmap(r);
	return -EAGAIN;
}
module_init(hostpin_init);
MODULE_DESCRIPTION("Looks at the wake line of the Wi-Fi chip");
MODULE_LICENSE("GPL");
