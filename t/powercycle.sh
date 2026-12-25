# switches the Wi-Fi chip off and on (only its own SD controller), when it no longer answers on the bus
svc wifi disable; rmmod wifilab 2>/dev/null; rmmod ath10k_sdio 2>/dev/null; D=/sys/bus/platform/drivers/dwmmc_exynos
[ "$(readlink /sys/class/mmc_host/mmc1 | grep -c 13550000.mmc)" = 1 ] || exit 1
echo 13550000.mmc > $D/unbind; sleep 2; echo 13550000.mmc > $D/bind; sleep 4; ls /sys/bus/mmc/devices; dmesg | grep -E 'mmc[0-9]|dwmmc' | tail -5 | cut -c1-120
