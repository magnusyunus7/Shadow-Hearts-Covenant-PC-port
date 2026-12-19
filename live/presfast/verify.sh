#!/bin/bash
# verify.sh <candidate>: final video memory of every saved capture against the release before (claude-ringskip's bench), four set-ups each
W=$(cd "$(dirname "$0")/.." && pwd); G=$W/vulkan-prototype/game; cd $W/claude-presfast
for cap in $W/claude-stab/cap-*.bin $G/captures/*.pre $G/captures/*.bin $G/bench/*cap_1.bin.pre $G/bench/menu-cap_1.bin; do
  [ -s "$cap.gif" ] || continue
  for cfg in "8 amd" "3 amd" "8 cpu" "2 cpu"; do
    w=${cfg% *}; m=${cfg#* }; f=../claude-ownsplit/ref/$(basename $cap).$w.$m
    [ -s $f ] || PS2X_GS_WORKERS=$w timeout 200 ../claude-ringskip/gsbench-ringrows.exe $m ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 > $f
    n=$(PS2X_GS_WORKERS=$w timeout 200 ./$1.exe $m ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1)
    a=$(grep -o 'vram=.*' $f); b=$(echo "$n" | grep -o 'vram=.*'); [ "$a" = "$b" ] && [ -n "$a" ] && r=SAME || r=DIFF
    echo "$r $(basename $cap) $w $m"
  done
done
