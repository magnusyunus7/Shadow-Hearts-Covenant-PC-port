#!/bin/sh
# verify.sh : replays every captures/*.pre plus the bench field/title captures with gsbench-titlesimd
# (byte-by-byte T4/T8H uploads) and gsbench-t4upload (8-pixel uploads) at several worker counts and
# GPU modes; prints SAME/DIFF per run (VRAM hash after the replay).
W=$(cd "$(dirname "$0")/.." && pwd)
G=$W/vulkan-prototype/game
cd $W/claude-t4upload
for cap in $G/captures/*.pre $G/bench/field-cap_1.bin.pre $G/bench/title-cap_1.bin.pre; do
  for cfg in "8 amd" "3 amd" "8 cpu" "1 amd"; do
    set -- $cfg
    a=$(PS2X_GS_WORKERS=$1 ../claude-titlesimd/gsbench-titlesimd.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    b=$(PS2X_GS_WORKERS=$1 ./gsbench-t4upload.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    [ "$a" = "$b" ] && [ -n "$a" ] && echo "SAME $(basename $cap) W=$1 $2 $a" || echo "DIFF $(basename $cap) W=$1 $2 old=$a new=$b"
  done
done
