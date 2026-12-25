#!/usr/bin/env bash
# usage: wifi.sh lab               - unload the ROM's Wi-Fi driver, load the test module (Android's Wi-Fi is off meanwhile)
#        wifi.sh android           - the ROM's driver and Wi-Fi back, waits for a connection
#        wifi.sh beside            - loads the test module next to the ROM's driver, for the commands win, winset, wdump
#        wifi.sh wl COMMAND...     - runs lab/wl on the tablet (see lab/wl.c)
#        wifi.sh push|pull FILE... - files to and from the work directory on the tablet (pull: into private/)
# On the shared tablet call it through tablet.sh
cd "$(dirname "$(realpath "$0")")"; S=${ANDROID_SERIAL:-$(cat private/serial 2>/dev/null)}; [ "$S" ] && export ANDROID_SERIAL="$S"; T=/data/local/tmp/wifi
state() { adb shell "cmd wifi status 2>/dev/null | grep -oE 'Wifi is (enabled|disabled|connected|not connected)|Supplicant state: [A-Z_]+' | sort -u | tr '\n' ' '"; echo; }
case $1 in
lab) adb shell "mkdir -p $T; svc wifi disable; sleep 3; rmmod ath10k_sdio 2>/dev/null; rmmod wifilab 2>/dev/null; true"; adb push -q kmod/wifilab.ko out/wl $T/; adb shell "chmod 755 $T/wl; insmod $T/wifilab.ko; sleep 1; ls -l /dev/wifilab; lsmod | grep -E 'ath10k_sdio|wifilab'";;
android) adb shell "rmmod wifilab 2>/dev/null; for m in ath ath10k_core ath10k_sdio; do lsmod | grep -q \"^\$m \" || insmod /vendor_dlkm/lib/modules/\$m.ko; done; sleep 4; ls /sys/class/net | grep -c wlan; svc wifi enable"; for i in $(seq 20); do sleep 2; adb shell "cmd wifi status" 2>/dev/null | grep -q 'Wifi is connected' && break; done; state;;
wl) shift; adb shell "cd $T && ./wl $(printf "'%s' " "$@")";;
push) shift; adb push -q "$@" $T/;;
pull) shift; for f; do adb pull -q $T/$f private/; done;;
beside) adb shell "mkdir -p $T; rmmod wifilab 2>/dev/null"; adb push -q kmod/wifilab.ko out/wl $T/; adb shell "chmod 755 $T/wl; insmod $T/wifilab.ko; ls /dev/wifilab";;
state) state;;
*) sed -n 2,8p "$0";;
esac
