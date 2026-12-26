#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: run.sh  - tests on the PC (needs gcc and OpenSSL; on NixOS both come from nix-shell)
cd "$(dirname "$(realpath "$0")")"; mkdir -p ../out/test
B='gcc -O2 -Wall -Wextra -o ../out/test/ccmp ccmp.c ../fw/ccmp.c -lcrypto && ../out/test/ccmp && gcc -O2 -Wall -Wextra -fsanitize=address,undefined -o ../out/test/rekey rekey.c ../fw/rekey.c ../fw/ccmp.c -lcrypto && ../out/test/rekey'
if echo '#include <openssl/evp.h>' | gcc -E - > /dev/null 2>&1; then sh -c "$B"; else nix-shell -p gcc openssl --run "$B"; fi
sed -n '/^static void checksum/,/^}/p' ../fw/station.c > ../out/test/checksum.h; gcc -O2 -Wall -Wextra -o ../out/test/checksum checksum.c && ../out/test/checksum
sed -n '/^\/\* bits per symbol/,/^void transmit_start/p' ../fw/transmit.c | sed '$d' > ../out/test/airtime.h; gcc -O2 -Wall -Wextra -o ../out/test/airtime airtime.c && ../out/test/airtime
gcc -O2 -Wall -Wextra -fsanitize=address,undefined -o ../out/test/otp otp.c ../fw/calibrate.c && ../out/test/otp && P=../private/tablet && [ -f $P/otp.bin ] && ../out/test/otp $P/board.bin $P/otp.bin $P/board-calibrated.bin
true
