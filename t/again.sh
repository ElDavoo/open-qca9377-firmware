# SPDX-License-Identifier: MIT
# usage: again.sh BSSID  - on the tablet, as root: lets Android connect to the saved network of this access point as if the user had chosen it. After failed tests it
# blocks a network for minutes. Name and password stay on the tablet and are not shown
B=$1; F=/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml
N=$(iw dev wlan0 scan dump 2>/dev/null | awk -v b="$B" '/^BSS/{on=index($2,b)==1} on&&/^\tSSID:/{sub(/^\tSSID: /,""); print; exit}')
[ "$N" ] || { cmd wifi start-scan; sleep 5; N=$(iw dev wlan0 scan dump 2>/dev/null | awk -v b="$B" '/^BSS/{on=index($2,b)==1} on&&/^\tSSID:/{sub(/^\tSSID: /,""); print; exit}'); }
[ "$N" ] || { echo "access point not found"; exit 1; }
P=$(awk -v n="$N" 'index($0,"name=\"SSID\"") && index($0,"&quot;" n "&quot;"){on=1} on&&/name="PreSharedKey"/{sub(/.*&quot;/,"",$0) ; print; exit}' $F | sed 's/&quot;.*//; s/<\/string>.*//')
[ "$P" ] || P=$(awk -v n="$N" 'index($0,"name=\"SSID\"") && index($0,n){on=1} on&&/name="PreSharedKey"/{print; exit}' $F | sed 's/.*>&quot;//; s/&quot;<.*//')
[ "$P" ] || { echo "no saved password"; exit 1; }
cmd wifi connect-network "$N" wpa2 "$P" -b any > /dev/null 2>&1 && echo "asked"
