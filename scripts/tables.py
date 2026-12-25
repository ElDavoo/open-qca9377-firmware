#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: tables.py FILE OUT.c   - takes the settings that this revision of the chip needs out of the closed firmware FILE (container firmware-sdio-5.bin of your device): out/values.c
The ROM of the chip has tables of its own for its registers, but for an earlier revision. The closed firmware brings newer ones: lists of pairs (register, value) in its data. They are the
vendor's, so they are not in this repository, and this program looks for them by their shape: the first and last register and roughly how many. Gain tables of the transmitter are written through
two registers, address and data (0x1a7f0, 0x1a7f4). Only what differs from the ROM is needed, but the rest does no harm."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__))); import image
POINTER, DATA = 0x1a7f0, 0x1a7f4
# name, first and last register, number of pairs from ... to, which one of several alike
WANTED = [('receiver gain', 0x1a000, 0x1a1fc, 120, 130, 0), ('analogue part', 0x6000, 0x7414, 130, 150, 0), ('baseband', 0x19800, 0x1a7e0, 230, 260, 0),
          ('transmitter gain', POINTER, DATA, 97, 97, 0), ('transmitter', POINTER, DATA, 45, 60, 0)]
# limits of the receiver gain (up to step 53 instead of 48) and what belongs to them: with our setting of the preamplifier, which is shared with Bluetooth, the receiver is deaf with 0x19e44.
# 0x19e10 is set by radio_adapt()
NOT = {0x19e10, 0x19e44, 0x19e48, 0x19e80}
def register(x): return x % 4 == 0 and (0x6000 <= x < 0x6800 or 0x7400 <= x < 0x7500 or 0x19800 <= x < 0x1ac00)
def tables(segments):
    r = []
    for base, d in segments:
        for off in (0, 4):
            w = [struct.unpack_from('<II', d, o) for o in range(off, len(d) - 7, 8)]; i = 0
            while i < len(w):
                k = 0
                while i + k < len(w) and register(w[i + k][0]): k += 1
                if k >= 40 and sum(register(v) for a, v in w[i:i + k]) < k / 2: r.append((base + off + 8 * i, w[i:i + k]))
                i += max(k, 1)
    return sorted(r)
def find(segments):
    t = tables(segments); out = []
    for name, a, b, lo, hi, which in WANTED:
        f = [x for x in t if x[1][0][0] == a and x[1][-1][0] == b and lo <= len(x[1]) <= hi]
        if len(f) <= which: sys.exit(f'{name}: no such table in this file. The tables of other versions may look different')
        print(f'{name}: {len(f[which][1])} values from {f[which][0]:#x}' + (f' (first of {len(f)})' if len(f) > 1 else '')); out += [(r, v) for r, v in f[which][1] if r not in NOT]
    return out
if __name__ == '__main__':
    fw = dict(image.elements(open(sys.argv[1], 'rb').read()))['fw']
    v = find([(a, d) for a, d, n in image.segments(fw) if d])
    with open(sys.argv[2], 'w') as f:
        f.write('/* made by scripts/tables.py from the closed firmware: not for the repository */\n#include <stdint.h>\nconst uint32_t values_2g[] = {\n')
        f.writelines(f'\t{a:#x}, {x:#x},\n' for a, x in v); f.write('\t0 };\n')
