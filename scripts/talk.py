#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: talk.py RECORDING.log [-x] [FROM TO]  - the messages between ath10k and the firmware from its debug output (record.sh): HTC frames with their
service; -x with all bytes; FROM TO: only these message numbers"""
import re, struct, sys
SVC = {0x001: 'control', 0x100: 'WMI', 0x101: 'WMI BE', 0x102: 'WMI BK', 0x103: 'WMI VI', 0x104: 'WMI VO', 0x300: 'HTT'}
args = [a for a in sys.argv[1:] if a != '-x']; full = '-x' in sys.argv
lo, hi = (int(args[1], 0), int(args[2], 0)) if len(args) > 2 else (0, 1 << 30)
frames, cur = [], None
for l in open(args[0], errors='replace'):
    m = re.search(r'^\d+,\d+,(\d+),.*(sdio write|sdio readsb|sdio read|sdio writesb) ([0-9a-f]{8}): ((?:[0-9a-f]{2} ){1,16})', l)
    if not m:
        n = re.search(r'^\d+,\d+,(\d+),.*?: ((?:htc|htt|wmi|mac|boot|WMI|HTT|firmware|qca).*)', l)
        if n and not full and '-n' not in args: frames.append((int(n[1]), 'note', n[2].strip()[:150]))
        continue
    t, k, o, h = int(m[1]), m[2], int(m[3], 16), bytes.fromhex(m[4])
    if o == 0 or cur is None or cur[1] != k: cur = [t, k, bytearray()]; frames.append(cur)
    cur[2] += h
ep, i = {0: 'control'}, 0
for f in frames:
    i += 1
    if not lo <= i <= hi: continue
    if f[1] == 'note': print(f'{i:5} {f[0]/1e6:10.3f}        | {f[2]}'); continue
    t, k, d = f
    way = '->' if 'write' in k else '<-'
    print(f'{i:5} {t/1e6:10.3f} {way} {len(d):5} {d[:len(d) if full else 40].hex(" ", 4)}')
