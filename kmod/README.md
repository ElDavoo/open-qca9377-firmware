`wifilab` is a Linux kernel module and therefore **GPL-2.0-only**, unlike the rest of this repository (MIT). Only `wifilab.h`, the description of its three ioctls, is MIT.
It gives user space bare SDIO access to the chip while `ath10k_sdio` is not loaded. `build.sh` builds it.
