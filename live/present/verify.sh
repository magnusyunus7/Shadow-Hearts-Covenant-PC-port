#!/bin/sh
# verify.sh [candidate] : replays every captures/*.pre, the bench field/title captures and the menu capture with
# gsbench-shard (live backend) and gsbench-menu (menusprite + presentation without the state-lock wait) at several worker counts and GPU
# modes; prints SAME/DIFF per run (VRAM hash after the replay).
W=$(cd "$(dirname "$0")/.." && pwd)
G=$W/vulkan-prototype/game
cd $W/claude-present
CAND=${1:-gsbench-present}
for cap in $G/captures/*.pre $G/bench/field-cap_1.bin.pre $G/bench/title-cap_1.bin.pre $G/bench/menu-cap_1.bin $G/bench/menu-cap_1.bin.pre $G/bench/dmenu-cap_1.bin $G/bench/dmenu-cap_1.bin.pre; do
  for cfg in "8 amd" "3 amd" "8 cpu" "1 amd"; do
    set -- $cfg
    a=$(PS2X_GS_WORKERS=$1 ../claude-shardsplit/gsbench-shard.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    b=$(PS2X_GS_WORKERS=$1 ./$CAND.exe $2 ../vulkan-prototype/batched/sprite.spv 1 "$cap" "$cap.gif" 2>/dev/null | tail -1 | sed 's/.*vram=//')
    [ "$a" = "$b" ] && [ -n "$a" ] && echo "SAME $(basename $cap) W=$1 $2 $a" || echo "DIFF $(basename $cap) W=$1 $2 old=$a new=$b"
  done
done
