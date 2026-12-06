#!/bin/sh
# verify.sh : replays every captures/*.pre plus the bench field/title captures with gsbench-base and
# gsbench-async2 at several worker counts and GPU modes; prints DIFF lines for hash mismatches.
W=$(cd "$(dirname "$0")/.." && pwd)
G=$W/vulkan-prototype/game
cd $W/claude-gsasync2
for cap in $G/captures/*.pre $G/bench/field-cap_1.bin.pre $G/bench/title-cap_1.bin.pre; do
  for cfg in "8 amd" "3 amd" "8 cpu" "1 amd"; do
    set -- $cfg
    a=$(PS2X_GS_WORKERS=$1 ./gsbench-base.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    b=$(PS2X_GS_WORKERS=$1 ./gsbench-async2.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    [ "$a" = "$b" ] && [ -n "$a" ] && echo "SAME $(basename $cap) W=$1 $2 $a" || echo "DIFF $(basename $cap) W=$1 $2 base=$a async=$b"
  done
done
