#!/usr/bin/env bash
# usage: build.sh OUT.elf SOURCE...  - compiles for the chip's Xtensa core (toolchain.nix -> out/toolchain, or CROSS=prefix of another
# little-endian windowed Xtensa GCC with absolute literals)
set -e; H=$(dirname "$(realpath "$0")"); X=${CROSS:-$H/../out/toolchain/bin/xtensa-qca-elf-}; O=$1; shift
${X}gcc -Os -g -std=gnu17 -ffreestanding -fno-builtin --param=min-pagesize=0 -fno-jump-tables -mlongcalls -nostdlib -Wall -Wextra -I$H $CFLAGS -T $H/link.ld $H/rom.ld -Wl,--gc-sections,--no-relax -Wl,-Map,${O%.elf}.map -o $O "$@" -lgcc
${X}size $O
