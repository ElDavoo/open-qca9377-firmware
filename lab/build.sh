#!/usr/bin/env bash
# usage: build.sh [NAME...]  - builds lab/NAME.c for the tablet (arm64) into out/; needs an Android NDK (NDK=directory)
set -e; cd "$(dirname "$(realpath "$0")")"; mkdir -p ../out
P=$(realpath ${NDK:-../../../gpu/ndk/android-ndk-r30}/toolchains/llvm/prebuilt/linux-x86_64/bin)
for n in ${@:-wl}; do $P/clang --target=aarch64-linux-android30 -static -O2 -Wall -Wextra -o ../out/$n $n.c chip.c boot.c; done
