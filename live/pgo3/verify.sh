#!/bin/bash
# verify.sh <candidate>: final video memory of every saved capture against the stored results of earlier releases, four set-ups each, two at a time
W=$(cd "$(dirname "$0")/.." && pwd); G=$W/vulkan-prototype/game; export W; cd $W/claude-pgo3/w6; export X=$1
one() { cap=$1; w=$2; m=$3; f=../../claude-ownsplit/ref/$(basename $cap).$w.$m; [ -s $f ] || { echo "NOREF $(basename $cap) $w $m"; return; }
  n=$(PS2X_GS_WORKERS=$w timeout 200 ./$X.exe $m ../../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1)
  a=$(grep -o 'vram=.*' $f); b=$(echo "$n" | grep -o 'vram=.*'); [ "$a" = "$b" ] && [ -n "$a" ] && r=SAME || r=DIFF; echo "$r $(basename $cap) $w $m"; }
export -f one
for cap in $W/claude-stab/cap-*.bin $G/captures/*.pre $G/captures/*.bin $G/bench/*cap_1.bin.pre $G/bench/menu-cap_1.bin; do
  [ -s "$cap.gif" ] || continue
  for c in "8 amd" "3 amd" "8 cpu" "2 cpu"; do echo "$cap $c"; done
done | xargs -P 2 -L 1 bash -c 'one "$@"' _
