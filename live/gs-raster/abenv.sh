#!/bin/sh
# abenv.sh rounds exe "ENV=a ENV2=b" "ENV=c" ... : alternates replays of one exe under each env setting
cd "$(dirname "$0")"
R=$1; shift; EXE=$1; shift
CAP="../vulkan-prototype/game/captures/fusion-faedc369362f49d19d464b966a08672b_1.bin.pre"
for i in $(seq $R); do for e in "$@"; do
  echo "$e|$(env PS2X_GS_WORKERS=${W:-8} $e ./$EXE amd ../vulkan-prototype/batched/sprite.spv 1 "$CAP" "$CAP.gif" 2>/dev/null | tail -1)"
done; done | awk -F'|' '{split($2,f," "); t=f[3]; sub("best=","",t); sub("s","",t); if(!($1 in b)||t<b[$1])b[$1]=t; s[$1]+=t; n[$1]++; h[$1]=f[5]} END{for(e in b) printf "%-40s best=%.3f avg=%.3f %s\n", e, b[e], s[e]/n[e], h[e]}'
