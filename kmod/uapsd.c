// SPDX-License-Identifier: MIT
/*
 * For tests: a client that asks for U-APSD. Linux only does so on request (debugfs, which Android's kernel does not have). To be loaded before the Wi-Fi driver; queues: bit 0 voice,
 * 1 video, 2 background, 3 best effort
 */
#include <linux/kprobes.h>
#include <linux/module.h>
#include <net/mac80211.h>
static uint queues = 15, period;
module_param(queues, uint, 0444);
module_param(period, uint, 0444);
MODULE_PARM_DESC(period, "frames at once: 0: all, 1: 2, 2: 4, 3: 6");
static int before(struct kprobe *p, struct pt_regs *regs)
{
	struct ieee80211_hw *hw = (void *)regs->regs[0];

	hw->uapsd_queues = queues;
	hw->uapsd_max_sp_len = period;
	pr_info("uapsd: asked for %#x, %u at once\n", queues, period);
	return 0;
}
static struct kprobe probe = { .symbol_name = "ieee80211_register_hw", .pre_handler = before };
static int __init start(void) { return register_kprobe(&probe); }
static void __exit end(void) { unregister_kprobe(&probe); }
module_init(start);
module_exit(end);
MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("Let mac80211 ask for U-APSD as a client");
