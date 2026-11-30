#!/bin/bash
# run.sh -- the stage 1 test on the host.
#
#   run.sh <datadir> [autotest.txt]       every run of the list on x86 and on
#                                         ppu (qemu), one summary line per run
#   run.sh <datadir> ref [autotest.txt]   x86 only: the lines the console must
#                                         write to autotest_result.txt
#   run.sh <datadir> check <autotest_result.txt> [autotest.txt]
#                                         the console's results against x86
#
# <datadir> holds streams/ with the S00000NN.NSD/.NSF files. Build first:
# ./build.sh x86 && ./build.sh ppu
HT=$(cd "$(dirname "$0")" && pwd)
D=$1; shift
[ -d "$D/streams" ] || { echo "usage: $0 <datadir with streams/> [ref|check ...] [autotest.txt]"; exit 2; }
J=${JOBS:-$(nproc)}
mkdir -p "$HT/out"

ref() {  # $1 = list file or empty
  n=$("$HT/c1_x86" "$D" list $1 | wc -l)
  i=0
  while [ $i -lt $n ]; do
    timeout 900 "$HT/c1_x86" "$D" run $i $1 2>&1 | grep '^RUN \|^[CEQ] \|^CRASH'
    i=$((i + 1))
  done
}

case "$1" in
ref)
  shift; ref "$1"; exit 0 ;;
check)
  shift; R=$1; shift
  ref "$1" > "$HT/out/expected.txt"
  grep '^RUN \|^[CEQ] \|^CRASH' "$R" | tr -d '\r' > "$HT/out/console.txt"
  if diff -q "$HT/out/expected.txt" "$HT/out/console.txt" >/dev/null; then
    echo "console == x86: $(grep -c '^RUN ' "$HT/out/console.txt") runs, every checkpoint identical"
  else
    echo "differences (x86 <, console >):"
    diff "$HT/out/expected.txt" "$HT/out/console.txt" | head -40
  fi
  exit 0 ;;
esac

L=$1
"$HT/c1_x86" "$D" list $L > "$HT/out/list.txt" || exit 1
while read i desc; do
  (
    timeout 900 "$HT/c1_x86" "$D" run $i $L > "$HT/out/x86_$i.txt" 2>&1; rx=$?
    timeout 3600 qemu-ppc64 "$HT/c1_ppu" "$D" run $i $L > "$HT/out/ppu_$i.txt" 2>&1; rp=$?
    grep '^[CEQ] ' "$HT/out/x86_$i.txt" > "$HT/out/a_$i"; grep '^[CEQ] ' "$HT/out/ppu_$i.txt" > "$HT/out/b_$i"
    if cmp -s "$HT/out/a_$i" "$HT/out/b_$i" && [ $rx = 0 ] && [ $rp = 0 ]; then r=OK; else r="DIFF (rc $rx/$rp) first: $(diff "$HT/out/a_$i" "$HT/out/b_$i" | grep '^[<>]' | head -2 | tr '\n' ' ')"; fi
    echo "$i $desc: $r $(grep -h '^CRASH' "$HT/out/x86_$i.txt" "$HT/out/ppu_$i.txt" | head -1)"
  ) &
  while [ $(jobs -r | wc -l) -ge $J ]; do sleep 1; done
done < "$HT/out/list.txt"
wait
