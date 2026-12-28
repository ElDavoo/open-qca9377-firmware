#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: run.sh  - tests on the PC, about a minute (needs gcc and OpenSSL; on NixOS both come from nix-shell)
cd "$(dirname "$(realpath "$0")")"; mkdir -p ../out/test
O=../out/test; export CFLAGS="-O2 -Wall -Wextra" S="-fsanitize=address,undefined"
ccmp() { gcc $CFLAGS -o $O/ccmp ccmp.c ../fw/ccmp.c -lcrypto && $O/ccmp; }
rekey() { gcc $CFLAGS $S -o $O/rekey rekey.c ../fw/rekey.c ../fw/ccmp.c -lcrypto && $O/rekey; }
checksum() { sed -n '/^static void checksum/,/^}/p' ../fw/station.c > $O/checksum.h; gcc $CFLAGS -o $O/checksum checksum.c && $O/checksum; }
airtime() { sed -n '/^\/\* bits per symbol/,/^void transmit_start/p' ../fw/transmit.c | sed '$d' > $O/airtime.h; gcc $CFLAGS -o $O/airtime airtime.c && $O/airtime; }
otp() { gcc $CFLAGS $S -o $O/otp otp.c ../fw/calibrate.c && $O/otp || return 1; P=../private/tablet; [ ! -f $P/otp.bin ] || $O/otp $P/board.bin $P/otp.bin $P/board-calibrated.bin; }
join() { gcc $CFLAGS -Wno-pointer-to-int-cast $S -o $O/join join.c && $O/join; }
order() { sed -n '/^enum { WINDOW = 64/,/^}/p' ../fw/station.c > $O/order.h; gcc $CFLAGS $S -I$O -o $O/order order.c && $O/order; }
copy() { gcc -O2 -Wall -fno-strict-aliasing -o $O/copy copy.c && $O/copy; }
if [ "$1" != inside ] && ! echo '#include <openssl/evp.h>' | gcc -E - > /dev/null 2>&1; then exec nix-shell -p gcc openssl --run "$PWD/run.sh inside"; fi
# all at the same time; any that fails makes the whole fail
for t in ccmp rekey checksum airtime otp copy join order; do { $t > $O/$t.log 2>&1; echo $? > $O/$t.exit; } & done; wait
bad=0; for t in ccmp rekey checksum airtime otp copy join order; do cat $O/$t.log; [ "$(cat $O/$t.exit)" = 0 ] || { echo "FAILED: $t"; bad=1; }; done; exit $bad
