// SPDX-License-Identifier: MIT
/* For comparisons between firmwares: takes the 5 GHz channels away from wlan0, so that Android has to use 2.4 GHz; with band=5 those of 2.4 GHz. Unloading brings back those that were on before */
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/rtnetlink.h>
#include <net/cfg80211.h>
static int band = 2;
module_param(band, int, 0444);
MODULE_PARM_DESC(band, "the one that stays: 2 or 5");
static u64 was_off, orig_off;     /* channels that were off already; no band has more than 64 */
static int set(bool off)
{
	struct net_device *d;
	struct ieee80211_supported_band *b;
	int i, n = -ENODEV;

	rtnl_lock();
	d = __dev_get_by_name(&init_net, "wlan0");
	if (d && d->ieee80211_ptr) {
		b = d->ieee80211_ptr->wiphy->bands[band == 5 ? NL80211_BAND_2GHZ : NL80211_BAND_5GHZ];
		for (n = i = 0; b && i < b->n_channels; i++, n++) {
			struct ieee80211_channel *c = &b->channels[i];

			if (i >= 64)
				break;
			/* orig_flags too: a change of the country works out the flags again from them */
			if (off) {
				was_off |= (u64)!!(c->flags & IEEE80211_CHAN_DISABLED) << i;
				orig_off |= (u64)!!(c->orig_flags & IEEE80211_CHAN_DISABLED) << i;
				c->flags |= IEEE80211_CHAN_DISABLED;
				c->orig_flags |= IEEE80211_CHAN_DISABLED;
			} else {
				if (!(was_off >> i & 1))
					c->flags &= ~IEEE80211_CHAN_DISABLED;
				if (!(orig_off >> i & 1))
					c->orig_flags &= ~IEEE80211_CHAN_DISABLED;
			}
		}
	}
	rtnl_unlock();
	pr_info("only2g: %d channels %s\n", n, off ? "off" : "on");
	return n < 0 ? n : 0;
}
static int __init start(void) { return set(true); }
static void __exit end(void) { set(false); }
module_init(start);
module_exit(end);
MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("Take the channels of one band away from wlan0");
