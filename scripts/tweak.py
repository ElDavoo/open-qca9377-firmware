#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: tweak.py RATE WIDTH ["WORD=VALUE[/MASK] ..."]...  - firmware built with CFLAGS=-DEXPERIMENT: sends all bundles with this rate (0x80 | MCS, VHT 0xc0 | MCS) and width (0-2: 20, 40, 80 MHz) and changes words of
their descriptor (up to 6); counts for 2 seconds each what arrives. Something has to be sent meanwhile (ping -i 0.05). RATE 0: back to normal"""
import os, re, subprocess, sys, time
os.chdir(os.path.join(os.path.dirname(os.path.realpath(__file__)), '..'))
def symbol(n): return int(subprocess.run(['python3', 'scripts/image.py', 'symbol', 'out/fw.elf', n], capture_output=True, text=True).stdout, 16)
def chip(*c): return re.findall(r'(?m)^[0-9a-f]{8}: (.*)$', subprocess.run(['./wifi.sh', 'wl', 'try', *c], capture_output=True, text=True).stdout)
FORCE, TWEAK, COUNTS = symbol('station_force'), symbol('tx_tweak'), symbol('bundle_counts')
rate, width = int(sys.argv[1], 0), int(sys.argv[2], 0)
for g in sys.argv[3:] or ['']:
    c = [f'winset {TWEAK + 12 * i:#x} 0' for i in range(6)]
    for i, x in enumerate(g.split()[:6]):
        at, _, v = x.partition('='); v, _, m = v.partition('/')
        c += [f'winset {TWEAK + 12 * i + 4:#x} {at}', f'winset {TWEAK + 12 * i + 8:#x} {int(v, 16):#x}', f'winset {TWEAK + 12 * i:#x} {int(m or "ffffffff", 16):#x}']
    chip(*c, f'winset {FORCE + 4:#x} {rate:#x}', f'winset {FORCE + 8:#x} {width}', f'winset {FORCE:#x} {int(rate > 0)}')
    a = [int(x, 16) for x in chip(f'win {COUNTS:#x} 3')[0].split()]; time.sleep(2); b = [int(x, 16) for x in chip(f'win {COUNTS:#x} 3')[0].split()]
    print(f'{g or "as it is":44} bundles {b[0] - a[0]} frames {b[1] - a[1]} arrived {b[2] - a[2]}', flush=True)
