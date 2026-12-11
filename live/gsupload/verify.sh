#!/bin/sh
# verify.sh [candidate]: replays the recorded scenes (VRAM + packets) with gsbench-shard (old) and the
# candidate at several worker counts and GPU modes; SAME/DIFF of the final VRAM per run.
W=$(cd "$(dirname "$0")/.." && pwd); G=$W/vulkan-prototype/game; cd $W/claude-gsupload
CAND=${1:-gsbench-ring}
for cap in $G/captures/*.pre $G/captures/*.bin $G/bench/*cap_1.bin.pre $G/bench/menu-cap_1.bin; do
  [ -s "$cap.gif" ] || continue
  for cfg in "8 amd" "3 amd" "8 cpu" "2 cpu"; do
    set -- $cfg
    f=old/$(basename $cap).$1.$2; mkdir -p old
    [ -s $f ] || PS2X_GS_WORKERS=$1 ../claude-shardsplit/gsbench-shard.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 > $f
    o=$(cat $f); n=$(PS2X_GS_WORKERS=$1 timeout 100 ./$CAND.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1)
    a=${o##*vram=}; b=${n##*vram=}
    [ "$a" = "$b" ] && [ -n "$a" ] && r=SAME || r=DIFF
    echo "$r $(basename $cap) W=$1 $2 old=$(echo $o | grep -o 'best=[0-9.]*') new=$(echo $n | grep -o 'best=[0-9.]*') $a $b"
  done
done
