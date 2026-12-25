# usage: hour.sh MINUTES  - every 10 s: connected? 5 packets to the router and back. The result is in hour.log; first line: start
cd /data/local/tmp/wifi; G=$(ip route show dev wlan0 | grep -oE '^[0-9.]+/' | head -1 | sed 's,\.0/,.1,'); L=hour.log; S=$(cut -d. -f1 /proc/uptime); E=$((S + $1 * 60))
echo "start $(date +%H:%M:%S), firmware $(sha256sum /vendor/firmware/ath10k/QCA9377/hw1.0/firmware-sdio-5.bin | cut -c1-16)" > $L; dmesg -c > /dev/null
while N=$(cut -d. -f1 /proc/uptime); [ $N -lt $E ]; do
	echo "$((N - S)) $(cmd wifi status | grep -oE 'Supplicant state: [A-Z_]+' | cut -d' ' -f3 | sort -u | head -1) $(ping -c 5 -i 0.2 -W 1 -I wlan0 $G 2>/dev/null | grep -oE '[0-9]+ received' | cut -d' ' -f1) $(dmesg | grep -cE 'wlan0: (deauth|disassoc|authenticate)')" >> $L; sleep 9
done; echo "end $(date +%H:%M:%S)" >> $L
