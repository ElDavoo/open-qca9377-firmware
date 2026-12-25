// SPDX-License-Identifier: GPL-2.0-only
/*
 * Bare access to a Qualcomm Atheros QCA9377/QCA6174 on SDIO for user space, for research on its firmware.
 * The chip is ours while ath10k_sdio is not loaded. /dev/wifilab has four ioctls: power cycle the chip,
 * transfer bytes of function 1 (counting or fixed address), read/write one byte of function 0, and read/write
 * the chip's memory through its diagnostic window. The last one also works while ath10k_sdio owns the chip.
 * Everything else (loader, mailboxes, protocols) is done in user space.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/kprobes.h>
#include <linux/miscdevice.h>
#include <linux/mmc/card.h>
#include <linux/mmc/core.h>
#include <linux/mmc/host.h>
#include <linux/mmc/sdio.h>
#include <linux/mmc/sdio_func.h>
#include <linux/mmc/sdio_ids.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "wifilab.h"

#define MOST SZ_64K
static struct sdio_func *chip;
static bool on;
static u8 *bounce;
static DEFINE_MUTEX(lock);

/* CMD52 to function 0; the core's sdio_f0_writeb() refuses most addresses */
static int func0(struct mmc_card *card, bool write, u32 addr, u8 *val)
{
	struct mmc_command c = { .opcode = SD_IO_RW_DIRECT, .flags = MMC_RSP_R5 | MMC_CMD_AC };
	int ret;

	c.arg = (write ? 1u << 31 : 0) | (addr & 0x1ffff) << 9 | (write ? *val : 0);
	ret = mmc_wait_for_cmd(card->host, &c, 0);
	if (!ret && !write)
		*val = c.resp[0];
	return ret;
}

static void change(struct mmc_card *card, u32 addr, u8 clear, u8 set)
{
	u8 v = 0;

	func0(card, false, addr, &v);
	v = (v & ~clear) | set;
	func0(card, true, addr, &v);
}

/* the same bus settings as ath10k_sdio_config(): driver type D, interrupts without a clock, blocks of 256 bytes */
static int start(void)
{
	int ret;

	sdio_claim_host(chip);
	change(chip->card, SDIO_CCCR_DRIVE_STRENGTH, 7 << 4, 3 << 4);
	change(chip->card, 0xf2, 0, 0x0e);
	change(chip->card, 0x16, 0, 0x02);
	change(chip->card, 0xf0, 0xc0, 0x80);
	chip->enable_timeout = 100;
	ret = sdio_set_block_size(chip, 256);
	if (!ret)
		ret = sdio_enable_func(chip);
	on = !ret;
	sdio_release_host(chip);
	msleep(20);
	return ret;
}

static int cycle(void)
{
	int ret;

	sdio_claim_host(chip);
	if (on)
		sdio_disable_func(chip);
	on = false;
	ret = mmc_hw_reset(chip->card);
	sdio_release_host(chip);
	return ret ? ret : start();
}

static int transfer(struct wifilab_xfer __user *arg)
{
	struct wifilab_xfer x;
	int ret;

	if (copy_from_user(&x, arg, sizeof(x)))
		return -EFAULT;
	if (!x.len || x.len > MOST || x.addr > 0x1ffff)
		return -EINVAL;
	if ((x.flags & WIFILAB_WRITE) && copy_from_user(bounce, u64_to_user_ptr(x.data), x.len))
		return -EFAULT;
	sdio_claim_host(chip);
	if (x.flags & WIFILAB_WRITE)
		ret = x.flags & WIFILAB_FIXED ? sdio_writesb(chip, x.addr, bounce, x.len) : sdio_memcpy_toio(chip, x.addr, bounce, x.len);
	else
		ret = x.flags & WIFILAB_FIXED ? sdio_readsb(chip, bounce, x.addr, x.len) : sdio_memcpy_fromio(chip, bounce, x.addr, x.len);
	sdio_release_host(chip);
	if (!ret && !(x.flags & WIFILAB_WRITE) && copy_to_user(u64_to_user_ptr(x.data), bounce, x.len))
		ret = -EFAULT;
	return ret;
}

/* the chip's function while another driver has it: look through the SDIO bus, whose type is not exported */
static int is_chip(struct device *dev, const void *data)
{
	struct sdio_func *f = dev_to_sdio_func(dev);

	return f->vendor == SDIO_VENDOR_ID_ATHEROS && f->num == 1;
}

static struct sdio_func *foreign(void)
{
	static struct bus_type *bus;
	struct kprobe k = { .symbol_name = "kallsyms_lookup_name" };
	struct device *dev;

	if (!bus && !register_kprobe(&k)) {
		unsigned long (*look)(const char *name) = (void *)k.addr;

		unregister_kprobe(&k);
		bus = (void *)look("sdio_bus_type");
	}
	dev = bus ? bus_find_device(bus, NULL, NULL, is_chip) : NULL;
	return dev ? dev_to_sdio_func(dev) : NULL;
}

#define WIN_DATA 0x874
#define WIN_WRITE 0x878
#define WIN_READ 0x87c
static int window(struct sdio_func *f, struct wifilab_xfer __user *arg)
{
	struct wifilab_xfer x;
	__le32 *w = (void *)bounce;
	int ret = 0, i;

	if (copy_from_user(&x, arg, sizeof(x)))
		return -EFAULT;
	if (!x.len || x.len > MOST || x.len % 4 || x.addr % 4)
		return -EINVAL;
	if ((x.flags & WIFILAB_WRITE) && copy_from_user(bounce, u64_to_user_ptr(x.data), x.len))
		return -EFAULT;
	sdio_claim_host(f);
	for (i = 0; i < x.len / 4 && !ret; i++) {
		u32 a = x.addr + (x.flags & WIFILAB_FIXED ? 0 : 4 * i);

		if (x.flags & WIFILAB_WRITE) {
			sdio_writel(f, le32_to_cpu(w[i]), WIN_DATA, &ret);
			if (!ret)
				sdio_writel(f, a, WIN_WRITE, &ret);
		} else {
			sdio_writel(f, a, WIN_READ, &ret);
			if (!ret)
				w[i] = cpu_to_le32(sdio_readl(f, WIN_DATA, &ret));
		}
	}
	sdio_release_host(f);
	if (!ret && !(x.flags & WIFILAB_WRITE) && copy_to_user(u64_to_user_ptr(x.data), bounce, x.len))
		ret = -EFAULT;
	return ret;
}

/* hold=1: the ROM's driver gets no answers from the chip (scripts/takeover); it must not restart it. The calls that would do so return at once. */
static int skip(struct kprobe *p, struct pt_regs *regs)
{
	regs->regs[0] = 0;
	instruction_pointer_set(regs, regs->regs[30]);
	return 1;
}
static struct kprobe held = { .symbol_name = "ath10k_core_start_recovery", .pre_handler = skip };
static bool hold;
static int hold_set(const char *val, const struct kernel_param *kp)
{
	bool want;
	int ret = kstrtobool(val, &want);

	if (ret || want == hold)
		return ret;
	if (want) {
		held.addr = NULL;
		held.flags = 0;
		ret = register_kprobe(&held);
	} else {
		unregister_kprobe(&held);
	}
	if (!ret)
		hold = want;
	return ret;
}
static const struct kernel_param_ops hold_ops = { .set = hold_set, .get = param_get_bool };
module_param_cb(hold, &hold_ops, &hold, 0600);

static long lab_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct wifilab_byte b;
	int ret = -ENOTTY;

	mutex_lock(&lock);
	if (cmd == WIFILAB_WINDOW) {
		struct sdio_func *f = chip ? (on ? chip : NULL) : foreign();

		ret = f ? window(f, (void __user *)arg) : -ENODEV;
		if (f && !chip)
			put_device(&f->dev);
	} else if (!chip) {
		ret = -ENODEV;
	} else if (cmd == WIFILAB_CYCLE) {
		ret = cycle();
	} else if (cmd == WIFILAB_XFER) {
		ret = on ? transfer((void __user *)arg) : -ENETDOWN;
	} else if (cmd == WIFILAB_FUNC0) {
		if (copy_from_user(&b, (void __user *)arg, sizeof(b))) {
			ret = -EFAULT;
		} else {
			sdio_claim_host(chip);
			ret = func0(chip->card, b.write, b.addr, &b.val);
			sdio_release_host(chip);
			if (!ret && copy_to_user((void __user *)arg, &b, sizeof(b)))
				ret = -EFAULT;
		}
	}
	mutex_unlock(&lock);
	return ret;
}

static const struct file_operations lab_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = lab_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};
static struct miscdevice lab_dev = { .minor = MISC_DYNAMIC_MINOR, .name = "wifilab", .fops = &lab_fops, .mode = 0600 };

static int lab_probe(struct sdio_func *func, const struct sdio_device_id *id)
{
	mutex_lock(&lock);
	chip = func;
	on = false;
	mutex_unlock(&lock);
	dev_info(&func->dev, "wifilab: device %04x:%04x\n", func->vendor, func->device);
	return 0;
}

static void lab_remove(struct sdio_func *func)
{
	mutex_lock(&lock);
	sdio_claim_host(func);
	if (on) {
		sdio_disable_func(func);
		/* leave the chip as ath10k expects it: after a power cycle */
		mmc_hw_reset(func->card);
	}
	sdio_release_host(func);
	on = false;
	chip = NULL;
	mutex_unlock(&lock);
}

static const struct sdio_device_id lab_ids[] = {
	{ SDIO_DEVICE(SDIO_VENDOR_ID_ATHEROS, SDIO_DEVICE_ID_ATHEROS_AR6005) },
	{ SDIO_DEVICE(SDIO_VENDOR_ID_ATHEROS, SDIO_DEVICE_ID_ATHEROS_QCA9377) },
	{ }
};

/* keep the chip powered over a suspend of the host; the ioctls fail until the resume */
static int lab_suspend(struct device *dev)
{
	return sdio_set_host_pm_flags(dev_to_sdio_func(dev), MMC_PM_KEEP_POWER);
}

static int lab_resume(struct device *dev)
{
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(lab_pm, lab_suspend, lab_resume);

static struct sdio_driver lab_driver = {
	.name = "wifilab",
	.id_table = lab_ids,
	.probe = lab_probe,
	.remove = lab_remove,
	.drv.pm = &lab_pm,
};

static int __init lab_init(void)
{
	int ret;

	bounce = kmalloc(MOST, GFP_KERNEL);
	if (!bounce)
		return -ENOMEM;
	ret = misc_register(&lab_dev);
	if (!ret) {
		ret = sdio_register_driver(&lab_driver);
		if (ret)
			misc_deregister(&lab_dev);
	}
	if (ret)
		kfree(bounce);
	return ret;
}

static void __exit lab_exit(void)
{
	if (hold)
		unregister_kprobe(&held);
	sdio_unregister_driver(&lab_driver);
	misc_deregister(&lab_dev);
	kfree(bounce);
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_DESCRIPTION("Bare SDIO access to a QCA9377 for user space");
MODULE_LICENSE("GPL");
