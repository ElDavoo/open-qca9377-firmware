// SPDX-License-Identifier: MIT
/*
 * Corrects a fault of Linux's dw_mmc driver in the running kernel (the SDIO controller of the Exynos 7870): without DMA it writes words of 8 bytes and keeps what is left over. If the last piece of a
 * buffer is so short that it only fills up what was kept before, without making it a whole word, those bytes never leave. That happens if the end of the buffer lies just behind a page boundary. The
 * transfer then never ends, "there is room" (TXDR) comes 125,000 times a second, and the processor that serves all interrupts stands still. For kernels without the correction.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/unaligned.h>
#include <linux/delay.h>
#include <linux/mmc/host.h>
#include <linux/mmc/mmc.h>
#include "../../../src/linux-wwan/drivers/mmc/host/dw_mmc.h"

static unsigned long saved;
module_param(saved, ulong, 0444);
MODULE_PARM_DESC(saved, "transfers that would have stood still");
static bool log;
module_param(log, bool, 0644);
static struct dw_mci *host;
static void (*before)(struct dw_mci *host, void *buf, int cnt);

static void push(struct dw_mci *h, void *buf, int n)
{
	u8 *from = buf, *kept = (u8 *)&h->part_buf;
	bool last = h->data->bytes_xfered + n == h->data->blksz * h->data->blocks, only_kept = h->part_buf_count && h->part_buf_count + n < 8;

	while (n) {
		if (!h->part_buf_count && n >= 8) {
			mci_fifo_l_writeq(h->fifo_reg, get_unaligned((u64 *)from));
			from += 8; n -= 8;
			continue;
		}
		kept[h->part_buf_count++] = *from++; n--;
		if (h->part_buf_count == 8) { mci_fifo_l_writeq(h->fifo_reg, h->part_buf); h->part_buf_count = 0; }
	}
	if (!last || !h->part_buf_count) return;
	mci_fifo_l_writeq(h->fifo_reg, h->part_buf);
	if (only_kept) {
		saved++;
		if (log) pr_info("piofix: %u bytes, %d of them at the end\n", h->data->blksz * h->data->blocks, h->part_buf_count);
	}
}
static int __init start(void)
{
	char name[64];
	struct device *d = bus_find_device_by_name(&platform_bus_type, NULL, "13550000.mmc");

	host = d ? dev_get_drvdata(d) : NULL;
	put_device(d);
	if (!host || host->dev != d || host->data_shift != 3 || !host->push_data) { pr_err("piofix: not the driver that was expected\n"); return -ENODEV; }
	before = host->push_data;
	snprintf(name, sizeof(name), "%ps", before);
	if (!strstarts(name, "dw_mci_push_data64_32")) { pr_err("piofix: only for controllers with two halves for each word, not %s\n", name); return -ENODEV; }
	WRITE_ONCE(host->push_data, push);
	pr_info("piofix: %s replaced\n", name);
	return 0;
}
static void __exit end(void) { WRITE_ONCE(host->push_data, before); msleep(100); }
module_init(start);
module_exit(end);
MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("dw_mmc: send the last bytes of a transfer without DMA");
