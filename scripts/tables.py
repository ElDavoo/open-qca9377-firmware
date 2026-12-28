#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: tables.py FILE [OUT.c]   - takes the settings that this revision of the chip needs out of the closed firmware FILE (container firmware-sdio-5.bin of your device): out/values.c
The ROM of the chip has tables for its registers, but for an earlier revision. The closed firmware brings newer ones in its data, built like the "ini" tables of ath9k. They are the vendor's,
so they are not in this repository, and this program looks for them. For most there is a list of 50 places, each (rows << 16 | kind << 8 | 1, address); fw/tables.h explains the kinds. The
gain tables, two of each for different types of boards, are not in the list: they are found by their registers. Those of the transmitter are written through two registers, address and data
(0x1a7f0, 0x1a7f4). Without OUT.c it only shows what it finds."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__))); import image
POINTER, DATA, ANY = 0x1a7f0, 0x1a7f4, 0xff
WORDS = {0: 2, 1: 6, 2: 3}							# in a row of each kind
class Tables:
    def __init__(self, segments): self.seg = segments; self.w = [(b, struct.unpack_from(f'<{len(d) // 4}I', d)) for b, d in segments]
    def words(self, a, n):
        for b, w in self.w:
            if b <= a and a + 4 * n <= b + 4 * len(w): return w[(a - b) // 4:(a - b) // 4 + n]
    def rows(self, h, p):
        """the words of a table of the list, None: this is no entry of the list"""
        n, k = h >> 16, h >> 8 & 0xff
        if h & 0xff != 1 or k not in WORDS or not 1 <= n < 600 or p % 4: return None
        w = self.words(p, n * WORDS[k])
        return w if w and all(0x1000 <= x < 0x30000 and x % 4 == 0 for x in w[::WORDS[k]]) else None
    def list(self):
        """{place: (kind, words)}. The list is where most entries are; place 2 begins with 0x19800"""
        best = {}
        for b, w in self.w:
            for i in range(len(w) - 100):
                r = self.rows(w[i + 4], w[i + 5])
                if not r or r[0] != 0x19800: continue
                f = {n: (w[i + 2 * n] >> 8 & 0xff, r) for n in range(50) for r in [self.rows(w[i + 2 * n], w[i + 2 * n + 1])] if r}
                if len(f) > len(best): best = f
        return best
    def find(self, step, *registers):
        """addresses of tables with these registers in every step-th word"""
        return [b + 4 * i for b, w in self.w for i in range(len(w) - step * len(registers) + 1) if all(w[i + step * k] == r for k, r in enumerate(registers))]
def find(segments):
    """[(place, kind, type, words)], the values for each channel and those that depend on the type"""
    t = Tables(segments); out = [(n, k, ANY, w) for n, (k, w) in sorted(t.list().items())]
    if len(out) < 10: sys.exit('no list of tables in this file: that of other versions may look different')
    send = [a for a in t.find(2, POINTER, DATA, DATA, DATA) if set(t.words(a, 194)[2::2]) == {DATA}][:2]
    def two(place, kind, rows, step, *registers):				# the last two before those of the transmitter: type 1, then the other
        f = [a for a in t.find(step, *registers) if a < send[0]][-2:]
        for a, typ in zip(f, (1, 0)): out.append((place, kind, typ, t.words(a, rows * WORDS[kind])))
    gain = [a for a in t.find(2, *range(0x1a000, 0x1a200, 4))][:2]
    for a, typ in zip(gain, (1, 0)): out.append((6, 0, typ, t.words(a, 256)))
    more = [a for a in t.find(2, *range(0x1b000, 0x1b200, 4))][:2]
    if len(more) != 2: sys.exit('the second gain table of the receiver is missing in this file')
    for a, typ in zip(more, (1, 0)): out.append((7, 0, typ, t.words(a, 256)))
    two(8, 0, 11, 2, 0x1a2dc, 0x1a2e0, 0x1a2e4, 0x1a2e8, 0x1a670)
    for a, typ in zip(send, (1, 0)): out.append((9, 0, typ, t.words(a, 194)))
    two(10, 2, 2, 3, 0x19e44, 0x19e48); two(11, 2, 2, 3, 0x1a410, 0x1a420)
    same = lambda a: len({x >> 20 for x in t.words(a + 4, 25)}) < 14
    ch = [a for a in t.find(26, 0x6194, 0x6228, 0x6254) if same(a)]; more = [a for a in t.find(1, 0x626c) if t.words(a, 26) and same(a) and min(t.words(a + 4, 25)) > 0xffffff]
    if len(out) < 20 or not ch or len(more) != 2: sys.exit('a table is missing in this file: that of other versions may look different')
    return sorted(out, key=lambda x: x[0]), t.words(ch[0], 9 * 26), (t.words(more[1], 26), t.words(more[0], 26))
def kept(segments):
    """[(register, count, list)]: what MAC and radio lose without power. Four lists of (register, 0), found by their first ones: MAC, filters, rings, analogue part. Empty if this file has none"""
    t = Tables(segments); out = []
    for n, first in enumerate(((0x10008, 0x10014, 0x1001c), (0x102c0, 0x102c4, 0x102c8), (0x102e0, 0x102e4, 0x102e8), (0x6000, 0x6004, 0x6008))):
        at = [a for a in t.find(2, *first) if not any(t.words(a, 6)[1::2])]
        if len(at) != 1: return []
        a, last = at[0], 0
        while (w := t.words(a, 2)) and w[1] == 0 and w[0] > last and 0x6000 <= w[0] < 0x19000 and w[0] % 4 == 0:
            if out and out[-1][2] == n and w[0] == out[-1][0] + 4 * out[-1][1]: out[-1][1] += 1
            else: out.append([w[0], 1, n])
            last = w[0]; a += 8
    return out if sum(c for r, c, n in out) <= 800 else []
def load(file):
    fw = dict(image.elements(open(file, 'rb').read()))['fw']
    return [(a, d) for a, d, n in image.segments(fw) if d]
if __name__ == '__main__':
    out, channel, gain = find(load(sys.argv[1])); keep = kept(load(sys.argv[1]))
    if len(sys.argv) < 3:
        for p, k, t, w in out: print(f'place {p:2}: {len(w) // WORDS[k]:3} rows from {w[0]:#x}, kind {k}' + (f', type {t}' if t != ANY else ''))
        print(f'{sum(c for r, c, n in keep)} registers to save for the sleep')
        sys.exit()
    hexes = lambda w: ', '.join(f'{x:#x}' for x in w)
    with open(sys.argv[2], 'w') as f:
        f.write('/* made by scripts/tables.py from the closed firmware: not for the repository */\n#include "../fw/tables.h"\n')
        for i, (p, k, t, w) in enumerate(out): f.write(f'static const uint32_t t{i}[] = {{ {hexes(w)} }};\n')
        f.write('const struct table tables[] = {\n' + ''.join(f'\t{{ {p}, {k}, {t:#x}, {len(w) // WORDS[k]}, t{i} }},\n' for i, (p, k, t, w) in enumerate(out)) + '\t{ 0 } };\n')
        f.write('const uint32_t channel_values[CHANNEL_REGISTERS][CHANNEL_COLUMNS] = {\n' + ''.join(f'\t{{ {hexes(channel[i:i + 26])} }},\n' for i in range(0, 234, 26)) + '};\n')
        f.write('const uint32_t channel_gain[2][CHANNEL_COLUMNS] = {\n' + ''.join(f'\t{{ {hexes(g)} }},\n' for g in gain) + '};\n')
        f.write('const struct kept kept_registers[] = { ' + ''.join(f'{{ {r:#x}, {c}, {n} }}, ' for r, c, n in keep) + '{ 0 } };\n')
