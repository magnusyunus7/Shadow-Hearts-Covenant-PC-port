#!/bin/bash
# replay.sh <recording prefix>...: old against new on the recorded calls, two at a time; rp-<name>.txt, cov-<name>.txt
cd "$(dirname "$0")"; RUNS=${RUNS:-240}
for p in "$@"; do for r in $p-*.reg; do n=$(basename $r .reg); [ -s $n.ram ] || continue; rm -f cov-$n.txt
  while [ $(jobs -rp | wc -l) -ge ${JOBS:-2} ]; do wait -n; done
  HOTREC=$r HOTCOV=cov-$n.txt nice -n 19 ../test/hottest.exe $n.ram $RUNS ${SEED:-1} > rp-$n.txt 2>&1 & done; done; wait
for p in "$@"; do for f in rp-$p-*.txt; do echo "$f $(tail -1 $f)"; grep -h "^DIFF\|^BAD" $f | head -3; done; done
