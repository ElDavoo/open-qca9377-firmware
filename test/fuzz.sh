#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# usage: fuzz.sh [SECONDS]   - random frames and messages against the firmware's code on the PC, with address checks; needs clang with libFuzzer. JOBS=N processes; finds: out/fuzz/ or $OUT
cd "$(dirname "$(realpath "$0")")/.."; S=${1:-60}; O=${OUT:-out/fuzz}; mkdir -p $O/corpus
export C="${CLANG:-clang} -std=gnu17 -O1 -g -w -Ifw -fno-builtin -fsanitize=fuzzer-no-link,address,bounds,null,shift-exponent,integer-divide-by-zero -fno-sanitize-recover=all" O
echo station ap wake rekey ccmp wmi htt scan seek power htc | tr ' ' '\n' | xargs -P 12 -I{} sh -c '$C -c fw/{}.c -o $O/{}.o && objcopy --rename-section .data=fwdata --rename-section .bss=fwbss,alloc,load,data,contents $O/{}.o' || exit 1
$C -c test/fuzz.c -o $O/main.o && ${CLANG:-clang} -fsanitize=fuzzer,address,undefined $O/*.o -o $O/fuzz || exit 1
rm -f $O/log*; for j in $(seq ${JOBS:-1}); do $O/fuzz -max_total_time=$S -max_len=4096 -timeout=5 -reload=5 -print_final_stats=1 -artifact_prefix=$O/ $O/corpus > $O/log$j 2>&1 & done; wait
grep -hE 'runtime error|ERROR: |SUMMARY' $O/log* | sed 's/==[0-9]*==//; s/0x[0-9a-f]*//g' | sort | uniq -c | sort -rn | head -20
echo "$(cat $O/log* | grep -oE 'executed_units: [0-9]+' | awk '{n += $2} END {print n + 0}') inputs, $(cat $O/log* | grep -oE 'cov: [0-9]+' | cut -d' ' -f2 | sort -n | tail -1) places reached"
