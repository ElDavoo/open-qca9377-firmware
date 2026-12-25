#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: wide.py save FILE | wide.py diff ORIGINAL OURS...  - all readable register blocks of the chip, without the keys (0x18800) and what blocks the bus (0x198e4-0x19bfc)"""
import os, re, subprocess, sys
os.chdir(os.path.join(os.path.dirname(os.path.realpath(__file__)), '..'))
BLOCKS = [(0x1000, 0x1100), (0x5000, 0x5100), (0x6000, 0x6400), (0x7400, 0x7440), (0x10000, 0x10100), (0x17000, 0x170c0), (0x18000, 0x18800), (0x19800, 0x198e4), (0x19c00, 0x1a880), (0x20000, 0x20040), (0x38000, 0x38060), (0x3a000, 0x3a0c0)]
def save(f):
    with open(f, 'w') as o:
        for a, b in BLOCKS:
            for x in range(a, b, 0xf0):
                r = subprocess.run(['./wifi.sh', 'wl', 'try', f'win {x:#x} {min(0xf0, b - x) // 4}'], capture_output=True, text=True); o.write(r.stdout)
def load(f):
    d = {}
    for l in open(f):
        m = re.match(r'([0-9a-f]{8}): (.*)', l)
        if m:
            for i, w in enumerate(m[2].split()): d[int(m[1], 16) + 4 * i] = w
    return d
if sys.argv[1] == 'save': save(sys.argv[2])
else:
    a = load(sys.argv[2]); bs = [load(f) for f in sys.argv[3:]]
    for k in sorted(a):
        o = [b.get(k, '-') for b in bs]
        if all(x != a[k] for x in o) and a[k] != 'deadc0de': print(f'{k:x}: original {a[k]} ours {" ".join(o)}')
