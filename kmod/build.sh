#!/usr/bin/env bash
# builds wifilab.ko for the test kernel; the kernel source and build directory are those of the tablet project
D=$(dirname "$(realpath "$0")"); R=${KROOT:-$(realpath $D/../../..)}; cd $R
nix-shell tools/kshell.nix --run "make -C ${KSRC:-src/linux-wwan} O=$R/${KOUT:-kout/wwan} M=$D ARCH=arm64 LLVM=1 HOSTCC=gcc LOCALVERSION=+ KBUILD_MODPOST_WARN=1 modules" 2>&1 | grep -v 'WARNING: modpost.*undefined' | tail -${LINES_SHOWN:-12}; ls -l $D/*.ko
