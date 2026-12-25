#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""usage: checklit.py PROGRAM.elf  - every literal that points into the code must be the start of a function (the linker's relaxation breaks this)"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import image
e, parts, sym = image.elf(open(sys.argv[1], 'rb').read()); text = next((a, b) for a, b in parts if a <= e < a + len(b)); ok = set(sym.values()); bad = 0
for a, b in parts:
    if a == text[0]: continue
    for i in range(0, len(b) - 3, 4):
        v = struct.unpack_from('<I', b, i)[0]
        if text[0] <= v < text[0] + len(text[1]) and v not in ok: print(f'{a + i:#x}: {v:#x} is no symbol'); bad = 1
sys.exit(bad)
