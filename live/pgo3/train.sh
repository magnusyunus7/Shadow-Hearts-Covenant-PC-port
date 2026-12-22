#!/bin/bash
# train.sh <secs> <save[:disc]>...: plays each save with the instrumented game and takes its counts (pgosweep) every 60 s, as the soak stops it hard
W=$(cd "$(dirname "$0")/.." && pwd); G=$W/vulkan-prototype/game
V="/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64"
S=$1; shift; mkdir -p $W/claude-pgo3/pgc
for a in "$@"; do i=${a%%:*}
  ( bash $W/claude-pgo3/soak_slow.sh pgo3train tr3 $S "PS2X_ERROR_BOX=0;PS2X_THREAD_PRIORITY=0;PS2X_GS_WORKERS=${GW:-2}" $a > $W/claude-pgo3/train-$i.out 2>&1; touch $W/claude-pgo3/done-$i ) &
  (sleep 12; py -3.11 -I $W/claude-pgo3/drive.py $W/claude-stab/tr3-$i.pad.txt $G/bench/run.log $S > $W/claude-pgo3/drive-$i.out 2>&1) &
  rm -f $W/claude-pgo3/done-$i; n=0; t=0
  while [ ! -e $W/claude-pgo3/done-$i ]; do sleep 5; t=$((t+5)); if [ $((t%60)) = 0 ] && [ $t -lt $((S-5)) ]; then n=$((n+1)); "$V/pgosweep.exe" ps2EntryRunner.vulkan-pgo3train.exe "$(cygpath -w $W/claude-pgo3/pgc)\\s$i-$n.pgc" > $W/claude-pgo3/sweep.log 2>&1; echo "$i $t s $(ls -la $W/claude-pgo3/pgc/s$i-$n.pgc 2>&1 | awk '{print $5}')"; fi; done
  wait; grep mean $W/claude-pgo3/train-$i.out
done
