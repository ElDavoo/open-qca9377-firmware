#!/system/bin/sh
# SPDX-License-Identifier: MIT
# Runs on the tablet as root: an access point with hostapd's own settings, without Android's.
# usage: ap.sh start MHZ [IFACE] [LINE...]   LINE: goes into hostapd's file, e.g. ieee80211w=2 wpa_key_mgmt=SAE 'ht_capab=[HT40+]' vht_oper_chwidth=1
#        ap.sh stop
# Name ${NAME:-tab-lab-test}, password ${PASS:-labtest-12345}, address 10.77.0.1, addresses for clients from 10.77.0.10
D=/data/local/tmp/wifi; C=$D/ap.conf; H=/vendor/bin/hw/hostapd; B=/data/adb/magisk/busybox
stop() { for f in ap.pid dhcp.pid; do [ -f $D/$f ] && kill $(cat $D/$f) 2>/dev/null; rm -f $D/$f; done; sleep 1; ip rule del pref 100 2>/dev/null; }
case "$1" in
stop) stop; exit;;
start) stop; F=$2; I=${3:-wlan0}; shift; shift; [ $# -gt 0 ] && shift;;
*) grep '^# ' "$0"; exit 1;;
esac
if [ $F -lt 3000 ]; then CH=$(((F - 2407) / 5)); M=g; else CH=$(((F - 5000) / 5)); M=a; fi
{ cat <<X
interface=$I
driver=nl80211
ctrl_interface=$D/ctrl
ssid=${NAME:-tab-lab-test}
country_code=IT
ieee80211d=1
hw_mode=$M
channel=$CH
ieee80211n=1
wmm_enabled=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=${PASS:-labtest-12345}
X
for l in "$@"; do echo "$l"; done; } > $C
settings get global wifi_on | grep -q 1 && [ $I = wlan0 ] && svc wifi disable && sleep 2
iw reg set IT; $H -B -P $D/ap.pid -f $D/ap.log $C || { tail -5 $D/ap.log; exit 1; }
sleep 2; ip addr flush dev $I; ip addr add 10.77.0.1/24 dev $I; ip rule add to 10.77.0.0/24 lookup main pref 100 2>/dev/null; ip route replace 10.77.0.0/24 dev $I table main
cat > $D/dhcp.conf <<X
start 10.77.0.10
end 10.77.0.50
interface $I
lease_file $D/leases
pidfile $D/dhcp.pid
option subnet 255.255.255.0
option router 10.77.0.1
option dns 10.77.0.1
option lease 3600
X
: > $D/leases; $B udhcpd -S $D/dhcp.conf; iw dev $I info | grep -oE 'channel .*'; grep -aE 'ENABLED|rror|ail' $D/ap.log | tail -3
