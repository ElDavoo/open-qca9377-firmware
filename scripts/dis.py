#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Xtensa disassembler for the QCA9377: little endian, windowed calls, literals at a fixed base (LITBASE 0x9bb000).
usage: dis.py [-n NAMES] [-i ADDRESS:FILE]... [-r FROM:TO] [-s] OUT
  -i  memory image (several), -r range to list (several), -n file with "ADDRESS NAME [text]" lines, -s instruction statistics only
Functions are found by their "entry" instruction and as targets of calls and literals; the rest is listed as data."""
import collections, re, struct, sys

LITBASE = 0x9bb000
B4 = [-1, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 16, 32, 64, 128, 256]
B4U = [32768, 65536] + B4[2:]
SR = {0: 'lbeg', 1: 'lend', 2: 'lcount', 3: 'sar', 4: 'br', 5: 'litbase', 12: 'scompare1', 16: 'acclo', 17: 'acchi', 72: 'windowbase', 73: 'windowstart',
      83: 'ptevaddr', 89: 'mmid', 90: 'rasid', 91: 'itlbcfg', 92: 'dtlbcfg', 96: 'ibreakenable', 97: 'memctl', 98: 'cacheattr', 99: 'atomctl', 104: 'ddr', 128: 'ibreaka0', 129: 'ibreaka1',
      144: 'dbreaka0', 145: 'dbreaka1', 160: 'dbreakc0', 161: 'dbreakc1', 176: 'configid0', 177: 'epc1', 178: 'epc2', 179: 'epc3', 180: 'epc4', 181: 'epc5', 182: 'epc6', 183: 'epc7', 192: 'depc',
      194: 'eps2', 195: 'eps3', 196: 'eps4', 197: 'eps5', 198: 'eps6', 199: 'eps7', 208: 'configid1', 209: 'excsave1', 210: 'excsave2', 211: 'excsave3', 212: 'excsave4', 213: 'excsave5', 214: 'excsave6', 215: 'excsave7',
      224: 'cpenable', 226: 'interrupt', 227: 'intclear', 228: 'intenable', 230: 'ps', 231: 'vecbase', 232: 'exccause', 233: 'debugcause', 234: 'ccount', 235: 'prid', 236: 'icount', 237: 'icountlevel', 238: 'excvaddr',
      240: 'ccompare0', 241: 'ccompare1', 242: 'ccompare2', 244: 'misc0', 245: 'misc1', 246: 'misc2', 247: 'misc3'}
def sx(v, n): return v - (1 << n) if v >> (n - 1) & 1 else v

class Mem:
    def __init__(s): s.r = []
    def add(s, a, d): s.r.append((a, d))
    def get(s, a, n):
        for b, d in s.r:
            if b <= a and a + n <= b + len(d): return d[a - b:a - b + n]
        return None
    def u32(s, a):
        d = s.get(a, 4)
        return struct.unpack('<I', d)[0] if d else None
    def text(s, a):
        """a printable zero-terminated string at a, or None"""
        for b, d in s.r:
            if b <= a < b + len(d):
                e = d.find(b'\0', a - b, a - b + 200)
                t = d[a - b:e] if e >= 0 else b''
                if len(t) >= 3 and all(32 <= c < 127 or c in (9, 10, 13) for c in t): return t.decode()
        return None

def decode(m, a):
    """(length, mnemonic, operand text, kind, target): kind is None, 'j', 'b' (branch), 'c' (call), 'x' (call by register), 'l' (literal), 'e' (end)"""
    d = m.get(a, 3) or (m.get(a, 2) or b'\0\0') + b'\0'
    w = d[0] | d[1] << 8 | d[2] << 16
    o, t, s, r, o1, o2 = w & 15, w >> 4 & 15, w >> 8 & 15, w >> 12 & 15, w >> 16 & 15, w >> 20
    A = lambda *x: ', '.join(f'a{i}' for i in x)
    i8 = w >> 16
    if o == 8: return 2, 'l32i.n', f'{A(t, s)}, {4 * r}', None, None
    if o == 9: return 2, 's32i.n', f'{A(t, s)}, {4 * r}', None, None
    if o == 10: return 2, 'add.n', A(r, s, t), None, None
    if o == 11: return 2, 'addi.n', f'{A(r, s)}, {t or -1}', None, None
    if o == 12:
        if t < 8:
            v = (t & 7) << 4 | r
            return 2, 'movi.n', f'a{s}, {v - 128 if v >= 96 else v}', None, None
        g = a + 4 + ((t & 3) << 4 | r)
        return 2, 'bnez.n' if t & 4 else 'beqz.n', f'a{s}, {g:#x}', 'b', g
    if o == 13:
        if r == 0: return 2, 'mov.n', A(t, s), None, None
        if r == 15 and s == 0 and t in (0, 1): return 2, ('ret.n', 'retw.n')[t], '', 'e', None
        if r == 15 and t == 2: return 2, 'break.n', f'{s}', None, None
        if r == 15 and t == 3: return 2, 'nop.n', '', None, None
        if r == 15 and t == 6: return 2, 'ill.n', '', 'e', None
        return 2, '?', f'{w & 0xffff:04x}', None, None
    if o > 13: return 8, 'flix?', f'{w:06x}', None, None
    if o == 1:
        g = LITBASE + ((w >> 8 | 0xffff0000) - (1 << 32)) * 4
        return 3, 'l32r', f'a{t}, {g:#x}', 'l', g
    if o == 2:
        n = {0: ('l8ui', 0), 1: ('l16ui', 1), 2: ('l32i', 2), 4: ('s8i', 0), 5: ('s16i', 1), 6: ('s32i', 2), 9: ('l16si', 1), 11: ('l32ai', 2), 14: ('s32c1i', 2), 15: ('s32ri', 2)}.get(r)
        if n: return 3, n[0], f'{A(t, s)}, {i8 << n[1]:#x}' if i8 > 9 else f'{A(t, s)}, {i8 << n[1]}', None, None
        if r == 10: v = sx(s << 8 | i8, 12); return 3, 'movi', f'a{t}, {v:#x}' if v > 9 else f'a{t}, {v}', None, None
        if r == 12: v = sx(i8, 8); return 3, 'addi', f'{A(t, s)}, {v}', None, None
        if r == 13: v = sx(i8, 8) * 256; return 3, 'addmi', f'{A(t, s)}, {v:#x}' if v > 0 else f'{A(t, s)}, -{-v:#x}', None, None
        if r == 7: return 3, {0: 'dpfr', 1: 'dpfw', 2: 'dpfro', 3: 'dpfwo', 4: 'dhwb', 5: 'dhwbi', 6: 'dhi', 7: 'dii', 12: 'ipf', 14: 'ihi', 15: 'iii'}.get(t, f'cache{t}'), f'a{s}, {i8 * 4:#x}', None, None
    if o == 5:
        n = t & 3; g = (a & ~3) + 4 + sx(w >> 6, 18) * 4
        return 3, f'call{4 * n}', f'{g:#x}', 'c', g & 0xffffffff
    if o == 6:
        n, k = t & 3, t >> 2
        if n == 0: g = a + 4 + sx(w >> 6, 18); return 3, 'j', f'{g:#x}', 'j', g
        if n == 1: g = a + 4 + sx(w >> 12, 12); return 3, ('beqz', 'bnez', 'bltz', 'bgez')[k], f'a{s}, {g:#x}', 'b', g
        g = a + 4 + sx(i8, 8)
        if n == 2: return 3, ('beqi', 'bnei', 'blti', 'bgei')[k], f'a{s}, {B4[r]}, {g:#x}', 'b', g
        if k == 0: return 3, 'entry', f'a{s}, {(w >> 12) * 8}', None, None
        if k == 1:
            if r in (0, 1): return 3, ('bf', 'bt')[r], f'b{s}, {g:#x}', 'b', g
            if r in (8, 9, 10): g = a + 4 + i8; return 3, ('loop', 'loopnez', 'loopgtz')[r - 8], f'a{s}, {g:#x}', 'b', g
        else: return 3, ('bltui', 'bgeui')[k - 2], f'a{s}, {B4U[r]}, {g:#x}', 'b', g
    if o == 7:
        g = a + 4 + sx(i8, 8)
        if r in (6, 7, 14, 15): return 3, 'bbsi' if r & 8 else 'bbci', f'a{s}, {t | (r & 1) << 4}, {g:#x}', 'b', g
        return 3, {0: 'bnone', 1: 'beq', 2: 'blt', 3: 'bltu', 4: 'ball', 5: 'bbc', 8: 'bany', 9: 'bne', 10: 'bge', 11: 'bgeu', 12: 'bnall', 13: 'bbs'}[r], f'{A(s, t)}, {g:#x}', 'b', g
    if o == 0:
        if o1 == 0:
            if o2 == 0:
                if r == 0:
                    if t == 8: return 3, 'ret', '', 'e', None
                    if t == 9: return 3, 'retw', '', 'e', None
                    if t == 10: return 3, 'jx', f'a{s}', 'e', None
                    if t >= 12: return 3, f'callx{4 * (t & 3)}', f'a{s}', 'x', s
                    if w == 0: return 3, 'ill', '', 'e', None
                if r == 1: return 3, 'movsp', A(t, s), None, None
                if r == 2: return 3, {0: 'isync', 1: 'rsync', 2: 'esync', 3: 'dsync', 8: 'excw', 12: 'memw', 13: 'extw', 15: 'nop'}.get(t, 'sync?'), '', None, None
                if r == 3:
                    if t == 0: return 3, {0: 'rfe', 1: 'rfue', 2: 'rfde', 4: 'rfwo', 5: 'rfwu'}.get(s, 'rfe?'), '', 'e', None
                    if t == 1: return 3, 'rfi', f'{s}', 'e', None
                    if t == 2: return 3, 'rfme', '', 'e', None
                if r == 4: return 3, 'break', f'{s}, {t}', None, None
                if r == 5: return 3, ('syscall', 'simcall')[s & 1], '', None, None
                if r == 6: return 3, 'rsil', f'a{t}, {s}', None, None
                if r == 7: return 3, 'waiti', f'{s}', None, None
                if r in (8, 9, 10, 11): return 3, ('any4', 'all4', 'any8', 'all8')[r - 8], f'b{t}, b{s}', None, None
            if o2 in (1, 2, 3):
                if o2 == 2 and s == t: return 3, 'mov', A(r, s), None, None
                return 3, ('and', 'or', 'xor')[o2 - 1], A(r, s, t), None, None
            if o2 == 4:
                if r < 4: return 3, ('ssr', 'ssl', 'ssa8l', 'ssa8b')[r], f'a{s}', None, None
                if r == 4: return 3, 'ssai', f'{s | (t & 1) << 4}', None, None
                if r in (6, 7): return 3, ('rer', 'wer')[r - 6], A(t, s), None, None
                if r == 8: return 3, 'rotw', f'{sx(t, 4)}', None, None
                if r in (14, 15): return 3, ('nsa', 'nsau')[r - 14], A(t, s), None, None
            if o2 == 5: return 3, 'tlb', f'{r}, {A(t, s)}', None, None
            if o2 == 6 and s < 2: return 3, ('neg', 'abs')[s], A(r, t), None, None
            if o2 >= 8: return 3, ('add', 'addx2', 'addx4', 'addx8', 'sub', 'subx2', 'subx4', 'subx8')[o2 - 8], A(r, s, t), None, None
        if o1 == 1:
            if o2 < 2: return 3, 'slli', f'{A(r, s)}, {32 - (t | (o2 & 1) << 4)}', None, None
            if o2 < 4: return 3, 'srai', f'{A(r, t)}, {s | (o2 & 1) << 4}', None, None
            if o2 == 4: return 3, 'srli', f'{A(r, t)}, {s}', None, None
            if o2 == 6: return 3, 'xsr', f'a{t}, {SR.get(w >> 8 & 255, w >> 8 & 255)}', None, None
            if o2 == 8: return 3, 'src', A(r, s, t), None, None
            if o2 == 9: return 3, 'srl', A(r, t), None, None
            if o2 == 10: return 3, 'sll', A(r, s), None, None
            if o2 == 11: return 3, 'sra', A(r, t), None, None
            if o2 in (12, 13): return 3, ('mul16u', 'mul16s')[o2 - 12], A(r, s, t), None, None
        if o1 == 2:
            if o2 < 5: return 3, ('andb', 'andbc', 'orb', 'orbc', 'xorb')[o2], f'b{r}, b{s}, b{t}', None, None
            n = {8: 'mull', 10: 'muluh', 11: 'mulsh', 12: 'quou', 13: 'quos', 14: 'remu', 15: 'rems'}.get(o2)
            if n: return 3, n, A(r, s, t), None, None
        if o1 == 3:
            if o2 < 2: return 3, ('rsr', 'wsr')[o2], f'a{t}, {SR.get(w >> 8 & 255, w >> 8 & 255)}', None, None
            if o2 < 4: return 3, ('sext', 'clamps')[o2 - 2], f'{A(r, s)}, {t + 7}', None, None
            if o2 < 12: return 3, ('min', 'max', 'minu', 'maxu', 'moveqz', 'movnez', 'movltz', 'movgez')[o2 - 4], A(r, s, t), None, None
            if o2 < 14: return 3, ('movf', 'movt')[o2 - 12], f'{A(r, s)}, b{t}', None, None
            return 3, ('rur', 'wur')[o2 - 14], f'a{r}, {s << 4 | t}' if o2 == 14 else f'a{t}, {w >> 8 & 255}', None, None
        if o1 in (4, 5): return 3, 'extui', f'{A(r, t)}, {s | (o1 & 1) << 4}, {o2 + 1}', None, None
        if o1 == 9 and o2 in (0, 4): return 3, ('l32e', '', '', '', 's32e')[o2], f'{A(t, s)}, {4 * r - 64}', None, None
    return 3, '?', f'{w:06x}', None, None

def functions(m, ranges):
    """addresses of functions: every aligned "entry a1" that follows the end of code or padding, plus call targets"""
    seen, todo = set(), []
    lits = set()
    for b, d in m.r:
        for i in range(0, len(d) - 3, 4): lits.add(struct.unpack_from('<I', d, i)[0])
    inside = lambda a: any(lo <= a < hi for lo, hi in ranges)
    for lo, hi in ranges:
        for a in range(lo + 3 & ~3, hi - 2, 4):
            d = m.get(a, 3)
            if d and d[0] == 0x36 and d[1] & 15 == 1 and d[2] < 0x40 and (a in lits): todo.append(a)
    code = {}
    while todo:
        f = todo.pop()
        if f in seen or not inside(f): continue
        seen.add(f)
        work = [f]
        while work:
            a = work.pop()
            while a not in code and m.get(a, 2):
                n, op, arg, kind, g = decode(m, a)
                if op in ('?', 'flix?', 'ill'): code[a] = (n, op, arg, kind, g); break
                code[a] = (n, op, arg, kind, g)
                if kind == 'c' and g not in seen: todo.append(g)
                if kind == 'b': work.append(g)
                if kind == 'j': a = g; continue
                if kind == 'e': break
                a += n
    return seen, code

def main():
    m, ranges, names, stat, out = Mem(), [], {}, False, None
    v = sys.argv[1:]
    while v:
        x = v.pop(0)
        if x == '-i': a, f = v.pop(0).split(':'); m.add(int(a, 0), open(f, 'rb').read())
        elif x == '-r': ranges.append(tuple(int(i, 0) for i in v.pop(0).split(':')))
        elif x == '-n':
            for l in open(v.pop(0)):
                p = l.split(None, 2)
                if len(p) > 1 and re.match('^(0x)?[0-9a-f]{6,8}$', p[0]): names[int(p[0], 16)] = p[1]
        elif x == '-s': stat = True
        else: out = x
    seen, code = functions(m, ranges)
    if stat:
        c = collections.Counter(i[1] for i in code.values())
        print(len(seen), 'functions,', len(code), 'instructions'); print(' '.join(f'{k}:{n}' for k, n in c.most_common()))
        return
    refs = collections.defaultdict(set)
    fn = sorted(seen)
    import bisect
    owner = lambda a: fn[bisect.bisect_right(fn, a) - 1] if fn and bisect.bisect_right(fn, a) else 0
    lab = lambda a: names.get(a) or f'f_{a:x}'
    targets = {g for n, op, arg, k, g in code.values() if k in ('b', 'j') and g}
    lines = []
    reg = {}
    for a in sorted(code):
        n, op, arg, k, g = code[a]
        note = ''
        if a in seen or a in targets: reg = {}
        if k == 'c': note = lab(g) if g in names else ''; arg = lab(g); refs[g].add(a)
        elif k == 'l':
            v = m.u32(g); r = int(arg.split(',')[0][1:]); arg = arg.split(',')[0]
            reg[r] = v
            if v is None: note = f'[{g:#x}]'
            else:
                arg += f', {v:#x}'
                if v in seen or v in names: note = lab(v); refs[v].add(a)
                else:
                    t = m.text(v)
                    if t: note = repr(t[:100])
        elif k == 'x':
            v = reg.get(g)
            if v is not None: note = lab(v); refs[v].add(a)
        elif op in ('l32i', 'l32i.n', 'l16ui', 'l8ui', 's32i', 's32i.n', 's16i', 's8i', 'l16si'):
            p = re.match(r'a(\d+), a(\d+), (\S+)', arg)
            v = reg.get(int(p[2])); off = int(p[3], 0)
            if v is not None and v >= 0x800: note = f'[{(v + off) & 0xffffffff:#x}]' + (' ' + names[v + off] if v + off in names else '')
            if op[0] == 'l': reg.pop(int(p[1]), None); 
            if op == 'l32i' or op == 'l32i.n':
                if v is not None and m.u32(v + off) is not None and v >= 0x900000: reg[int(p[1])] = m.u32(v + off)
        elif op in ('addmi', 'addi', 'addi.n'):
            p = re.match(r'a(\d+), a(\d+), (\S+)', arg); v = reg.get(int(p[2]))
            if v is not None: reg[int(p[1])] = (v + int(p[3], 0)) & 0xffffffff; note = f'{reg[int(p[1])]:#x}' if v >= 0x800 else ''
            else: reg.pop(int(p[1]), None)
        elif op in ('mov.n', 'mov'):
            p = re.match(r'a(\d+), a(\d+)', arg); v = reg.get(int(p[2]))
            if v is not None: reg[int(p[1])] = v
            else: reg.pop(int(p[1]), None)
        elif arg.startswith('a') and op not in ('entry',) and k is None: reg.pop(int(re.match(r'a(\d+)', arg)[1]), None)
        if k in ('c', 'x'):
            w = int(op.lstrip('calx') or 0)
            for r in [r for r in reg if r >= max(w, 1)]: reg.pop(r)
        lines.append((a, n, op, arg, note))
    with open(out, 'w') as o:
        for a, n, op, arg, note in lines:
            if a in seen:
                who = sorted({lab(owner(x)) for x in refs[a]})
                o.write(f'\n{a:08x} <{lab(a)}>:' + (f'  ; from {", ".join(who[:12])}{" ..." if len(who) > 12 else ""}' if who else '') + '\n')
            o.write(f'{a:8x}{"*" if a in targets else " "} {m.get(a, n).hex() if m.get(a, n) else "":6} {op:8} {arg}' + (f'\t; {note}' if note else '') + '\n')
    print(len(seen), 'functions,', len(code), 'instructions')

if __name__ == '__main__':
    main()
