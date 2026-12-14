#!/bin/sh
# verify.sh <candidate> [caps...]: as claude-gsown/verify.sh; own= palette/upload waits that waited only for the work they clash with.
W=$(cd "$(dirname "$0")/.." && pwd); G=$W/vulkan-prototype/game; cd $W/claude-clutring
CAND=$1; shift
[ $# -gt 0 ] || set -- $G/captures/*.pre $G/captures/*.bin $G/bench/*cap_1.bin.pre $G/bench/menu-cap_1.bin
for cap in "$@"; do
  [ -s "$cap.gif" ] || continue
  for cfg in "8 amd" "3 amd" "8 cpu" "2 cpu"; do
    w=${cfg% *}; m=${cfg#* }
    f=../claude-gsown/old/$(basename $cap).$w.$m
    [ -s $f ] || PS2X_GS_WORKERS=$w ../claude-gsupload/gsbench-all.exe $m ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 > $f
    o=$(cat $f); PS2X_GS_PARSTATS=1 PS2X_GS_WORKERS=$w timeout 100 ./$CAND.exe $m ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" > new.out 2>&1
    n=$(tail -1 new.out); own=$(grep -o "clutfwd=[0-9]*" new.out | tail -1 | cut -d= -f2)/$(grep -o "clutring=[0-9]*" new.out | tail -1 | cut -d= -f2)
    a=${o##*vram=}; b=${n##*vram=}
    [ "$a" = "$b" ] && [ -n "$a" ] && r=SAME || r=DIFF
    echo "$r $(basename $cap) $w $m own=$own $(echo $o | grep -o 'best=[0-9.]*') $(echo $n | grep -o 'best=[0-9.]*')"
  done
done
