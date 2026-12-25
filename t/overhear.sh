# usage: overhear.sh SECONDS FREQUENCY [WIDTH [MIDDLE]] [KIND]  - monitor mode with the loaded firmware: /data/local/tmp/wifi/heard.pcap. The connection is gone meanwhile. WIDTH as in iw: HT20 HT40+ 80MHz
cd /data/local/tmp/wifi; S=$1; shift
svc wifi disable; sleep 3; P=$(iw dev | grep -oE '^phy#[0-9]+' | head -1 | tr -d '#')
ip link set wlan0 down 2>/dev/null; iw phy $P interface add mon0 type monitor 2>&1; ip link set mon0 up 2>&1; iw dev mon0 set freq $* 2>&1
iw dev mon0 info | grep -E 'type|channel'
timeout -s INT $S tcpdump -i mon0 -s 0 -w heard.pcap 2>&1 | tail -3
ip link set mon0 down; iw dev mon0 del; svc wifi enable
