/* SPDX-License-Identifier: MIT */
/* ioctls of /dev/wifilab, see wifilab.c */
#ifndef WIFILAB_H
#define WIFILAB_H
#include <linux/ioctl.h>
#include <linux/types.h>
#define WIFILAB_WRITE 1	/* to the chip */
#define WIFILAB_FIXED 2	/* the address does not count up */
struct wifilab_xfer { __u32 addr, len, flags, pad; __u64 data; };
struct wifilab_byte { __u32 addr; __u8 write, val, pad[2]; };
#define WIFILAB_CYCLE _IO('W', 0)	/* power off and on, enable function 1 */
#define WIFILAB_XFER _IOW('W', 1, struct wifilab_xfer)
#define WIFILAB_WINDOW _IOW('W', 3, struct wifilab_xfer)	/* memory of the chip, word by word through the diagnostic window; works next to ath10k too */
#define WIFILAB_FUNC0 _IOWR('W', 2, struct wifilab_byte)
#endif
