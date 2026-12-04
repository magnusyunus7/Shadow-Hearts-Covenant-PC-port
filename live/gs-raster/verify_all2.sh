#!/bin/sh
# verify_all.sh exeA exeB : replays every capture with WS workers (default "1 8"), compares VRAM hashes
cd "$(dirname "$0")"
D="../vulkan-prototype/game/captures"
for pre in "$D"/*.bin.pre; do
  for w in ${WS:-1 8}; do
    ha=$(PS2X_GS_WORKERS=$w ./$1 amd ../vulkan-prototype/batched/sprite.spv 1 "$pre" "$pre.gif" 2>/dev/null | tail -1)
    hb=$(PS2X_GS_WORKERS=$w ./$2 amd ../vulkan-prototype/batched/sprite.spv 1 "$pre" "$pre.gif" 2>/dev/null | tail -1)
    va=${ha##*vram=}; vb=${hb##*vram=}
    ta=$(echo "$ha" | sed 's/.*best=\([0-9.]*\)s.*/\1/'); tb=$(echo "$hb" | sed 's/.*best=\([0-9.]*\)s.*/\1/')
    [ "$va" = "$vb" ] && r=SAME || r=DIFF
    echo "$r w=$w $(basename $pre) $va $vb  $ta -> $tb"
  done
done
