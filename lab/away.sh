#!/system/bin/sh
# SPDX-License-Identifier: MIT
# Runs on the tablet, started by scripts/away: tests the Wi-Fi chip while nobody can reach the tablet, then gives Wi-Fi back to Android.
# If there is no connection two minutes later, the tablet restarts. usage: away.sh SCRIPT SECONDS   (SCRIPT uses ./wl; its output goes to away.log)
cd /data/local/tmp/wifi; echo wifitest > /sys/power/wake_lock; exec > away.log 2>&1 < /dev/null
M=/vendor_dlkm/lib/modules
( sleep $(($2 + 150)); [ -e away.ok ] || { sync; reboot; } ) & W=$!
rm -f away.ok; date +%T
svc wifi disable; sleep 3; rmmod ath10k_sdio; rmmod wifilab 2>/dev/null; insmod ./wifilab.ko; sleep 1; ls /dev/wifilab
timeout $2 sh "$1"; echo "test ended with $?"
rmmod wifilab; for m in ath ath10k_core ath10k_sdio; do lsmod | grep -q "^$m " || insmod $M/$m.ko; done; sleep 4; ls /sys/class/net | grep wlan; svc wifi enable
for i in $(seq 50); do sleep 2; cmd wifi status 2>/dev/null | grep -q 'Wifi is connected' && { touch away.ok; echo "connected after $((i * 2)) s"; break; }; done
date +%T; dmesg | grep -iE 'ath10k|wifilab|mmc1' | tail -12 | cut -c1-160; sync
[ -e away.ok ] && kill $W; echo wifitest > /sys/power/wake_unlock; echo end
