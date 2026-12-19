#!/bin/bash
# soakprof.sh <exe> <tag> <env> <save[:disc]>...: random play (200 s) on each save while all threads are sampled for 130 s
W=$(cd "$(dirname "$0")/.." && pwd -W); G=$W/vulkan-prototype/game; X=$1 T=$2 E=$3; shift 3
for a in "$@"; do
  bash $W/claude-gamefast/soak.sh $X $T 200 "$E" $a > $W/claude-hotgen/prof/$T-${a%%:*}.txt 2>&1 & J=$!
  P=; for n in $(seq 1 60); do sleep 1; P=$(tasklist //FO CSV //NH 2>/dev/null | grep -i "ps2EntryRunner" | head -1 | cut -d, -f2 | tr -d '"'); [ -n "$P" ] && break; done
  sleep 45; $W/claude-allthr/allthr.exe $P 130 "$(cygpath -w $G/bench/run.log)" "$(cygpath -w $W/claude-hotgen/prof/$T-${a%%:*})" "$(cygpath -w $G/bench/run.out)" > /dev/null
  wait $J; head -2 $W/claude-hotgen/prof/$T-${a%%:*}.txt | cut -c1-150
done; echo "soakprof done"
