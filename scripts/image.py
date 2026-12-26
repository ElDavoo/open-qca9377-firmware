#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Firmware files of ath10k (container "QCA-ATH10K" with segmented images "SGMT").
usage: image.py list FILE                       - elements and segments
       image.py extract FILE DIRECTORY          - fw_ADDRESS.bin, otp_ADDRESS.bin for every segment
       image.py sgmt PROGRAM.elf OUT            - image for the ROM's loader (command "lz" of lab/wl)
       image.py symbol PROGRAM.elf NAME...      - addresses
       image.py add FILE PROGRAM.elf OUT        - an ath10k firmware file with the program added, which becomes the entry point
       image.py replace FILE PROGRAM.elf OUT [OTP.elf] - an ath10k firmware file with our program instead of the firmware, and the one that runs before it"""
import os, struct, sys

IE = {0: 'version', 1: 'timestamp', 2: 'features', 3: 'fw', 4: 'otp', 5: 'wmi', 6: 'htt', 7: 'swap'}
END, BOARD, START, EXEC = 0xffffffff, 0xfffffffe, 0xfffffffd, 0xfffffffc

def elements(d):
    """(name, data) of a container; a bare SGMT file counts as one element"""
    if d[:4] == b'SGMT':
        return [('fw', d)]
    assert d[:10] == b'QCA-ATH10K', 'not an ath10k firmware file'
    out, p = [], 12
    while p + 8 <= len(d):
        i, n = struct.unpack_from('<II', d, p)
        out.append((IE.get(i, str(i)), d[p + 8:p + 8 + n]))
        p += 8 + ((n + 3) & ~3)
    return out

def segments(d):
    """(address, data) of an uncompressed image; data is None for the entry point (START) and calls (EXEC)"""
    magic, flags = struct.unpack_from('<4sI', d)
    assert magic == b'SGMT', 'no segmented image'
    assert not flags & 1, 'compressed'
    p, out = 8, []
    while p + 8 <= len(d):
        a, n = struct.unpack_from('<II', d, p)
        p += 8
        if n == END:
            break
        if n in (BOARD, START, EXEC):
            out.append((a, None, n))
            continue
        out.append((a, d[p:p + n], n))
        p += n
    return out

def elf(d):
    """(entry point, [(address, data)], symbols) of a program"""
    assert d[:5] == b'\x7fELF\1', 'no 32 bit ELF file'
    entry, _, shoff = struct.unpack_from('<III', d, 24)
    shentsize, shnum, shstr = struct.unpack_from('<HHH', d, 46)
    sec = [struct.unpack_from('<10I', d, shoff + i * shentsize) for i in range(shnum)]
    parts, sym = [], {}
    for name, typ, flags, addr, off, size, link, info, align, ent in sec:
        if typ == 1 and flags & 2 and size:  # has contents and is loaded
            b = d[off:off + size]
            parts.append((addr, b + bytes(-len(b) % 4)))
        if typ == 2:
            so = sec[link][4]
            for i in range(0, size, 16):
                n, v = struct.unpack_from('<II', d, off + i)
                sym[d[so + n:d.index(b'\0', so + n)].decode()] = v
    lit = sym.get('lit_start')  # .lit4 starts in the ROM because of the linker's idea of the literal base, see fw/link.ld
    if lit: parts = [(a, b) if not a < lit <= a + len(b) else (lit, b[lit - a:]) for a, b in parts]
    return entry, [p for p in parts if p[1]], sym

def container(parts):
    """elements() backwards"""
    d = b'QCA-ATH10K\0\0'
    for name, b in parts: d += struct.pack('<II', {v: k for k, v in IE.items()}[name], len(b)) + b + bytes(-len(b) % 4)
    return d

def sgmt(entry, parts):
    d = struct.pack('<4sI', b'SGMT', 0)
    for a, b in parts: d += struct.pack('<II', a, len(b)) + b
    return d + struct.pack('<IIII', entry, START, 0, END)

if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    if sys.argv[1] in ('sgmt', 'symbol'):
        entry, parts, sym = elf(open(sys.argv[2], 'rb').read())
        if sys.argv[1] == 'symbol': print(' '.join(f'{sym[n]:#x}' for n in sys.argv[3:]))
        else: open(sys.argv[3], 'wb').write(sgmt(entry, parts))
        sys.exit()
    if sys.argv[1] == 'add':
        entry, parts, sym = elf(open(sys.argv[3], 'rb').read())
        old = elements(open(sys.argv[2], 'rb').read())
        new = [(n, sgmt(entry, [(a, b) for a, b, k in segments(d) if b is not None] + parts) if n == 'fw' else d) for n, d in old]
        open(sys.argv[4], 'wb').write(container(new) if len(old) > 1 else new[0][1])
        sys.exit()
    if sys.argv[1] == 'replace':
        entry, parts, sym = elf(open(sys.argv[3], 'rb').read())
        first = elf(open(sys.argv[5], 'rb').read()) if len(sys.argv) > 5 else None
        def ours(name, d):
            if name == 'fw': return sgmt(entry, parts)
            if name == 'otp' and first: return sgmt(*first[:2])
            if name == 'version': return b'open-qca9377-firmware\0'        # the driver shows it in the log
            if name == 'features': return bytes([d[0], d[1] | 1 << 10 - 8])    # raw-mode: we take frames from monitor interfaces
            return d
        open(sys.argv[4], 'wb').write(container([(n, ours(n, d)) for n, d in elements(open(sys.argv[2], 'rb').read())]))
        sys.exit()
    for name, d in elements(open(sys.argv[2], 'rb').read()):
        if d[:4] != b'SGMT':
            print(f'{name}: {d[:64]}')
            continue
        print(f'{name}: {len(d)} bytes')
        for a, s, n in segments(d):
            what = {START: 'entry point', EXEC: 'call', BOARD: 'board data'}.get(n) if s is None else f'{n:#x} bytes up to {a + n:#x}'
            print(f'  {a:#010x} {what}')
            if sys.argv[1] == 'extract' and s is not None:
                os.makedirs(sys.argv[3], exist_ok=True)
                open(f'{sys.argv[3]}/{name}_{a:08x}.bin', 'wb').write(s)
