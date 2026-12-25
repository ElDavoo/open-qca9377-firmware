#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: where.py ADDRESS...  - function that contains each address (the top two bits of return addresses are ignored)"""
import bisect, os, re, sys
P = os.path.join(os.path.dirname(os.path.realpath(__file__)), '../private/'); F = {}
for f in ('rom.c', 'fw.c'):
    for l in open(P + f, errors='replace'):
        m = re.match(r'// ---- ([0-9a-f]{8}) (\S+) size (\d+)', l)
        if m: F[int(m[1], 16)] = int(m[3])
S = sorted(F)
for x in sys.argv[1:]:
    a = int(x, 16) & 0x3fffffff
    if a < 0x400000: a |= 0x800000
    i = bisect.bisect(S, a) - 1; print(x, f'{S[i]:x}+{a - S[i]:#x} of {F[S[i]]}' if i >= 0 and a - S[i] < F[S[i]] + 8 else '-')
