#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reads a recording of "wl follow". usage: calls.py FILE count          - how often each function was called
       calls.py FILE list [FROM [TO]]   - the calls, nested, with register writes; positions in records"""
import collections, struct, sys
SLOTS = 480; CTL = 8 + SLOTS + SLOTS // 32
def slot_at(n): return 0x407e84 + 4 * n if n < 447 else 0x40858c + 4 * (n - 447) if n < 464 else 0x408580 + 4 * (n - 464)
def read(f):
    w = struct.unpack(f'<{len(f) // 4}I', f); orig = w[8:8 + SLOTS]; i = CTL; out = []; t = 0; last = None
    while i < len(w):
        kind, slot, clk = w[i] >> 28, w[i] >> 16 & 0xfff, w[i] & 0xffff
        n = {1: 6, 2: 2, 3: 3}.get(kind)
        if n is None or i + n > len(w): break
        if last is not None: t += (clk - last) & 0xffff
        last = clk; out.append((t, kind, slot, w[i + 1:i + n])); i += n
    return orig, out
if __name__ == '__main__':
    orig, rec = read(open(sys.argv[1], 'rb').read())
    if sys.argv[2] == 'count':
        c = collections.Counter(r[2] for r in rec if r[1] != 2)
        for s, n in c.most_common(int(sys.argv[3]) if len(sys.argv) > 3 else 60): print(f'{n:6} slot {s:3} [{slot_at(s):#x}] {orig[s]:x}')
    else:
        a = int(sys.argv[3]) if len(sys.argv) > 3 else 0; b = int(sys.argv[4]) if len(sys.argv) > 4 else a + 200; depth = 0
        for i, (t, k, s, v) in enumerate(rec[:b]):
            if k == 1:
                if i >= a: print(f'{i:6} {t * 2048 / 176e3:9.2f} ms ' + '  ' * depth + f'{orig[s]:x}({", ".join(hex(x) for x in v[1:])}) from {0x900000 | v[0] & 0xfffff if v[0] & 0x3fffffff < 0xa00000 and False else (v[0] & 0x3fffffff) | 0x800000:x}')
                depth += 1
            elif k == 2:
                depth = max(0, depth - 1)
                if i >= a: print(f'{i:6} {"":12}' + '  ' * depth + f'= {v[0]:#x}')
            elif i >= a: print(f'{i:6} {t * 2048 / 176e3:9.2f} ms ' + '  ' * depth + f'{["and", "write", "or"][0] if False else f"reg{s - 464}"} {v[0]:#x} <- {v[1]:#x}')
