#!/bin/bash
# replay.sh <capture>[:<drawing threads>]...: draws captures with the recording version, one after another (running copies share their counters, only the last one writes them); counts go to claude-pgo3/rq/<capture>-<threads>/
W=$(cd "$(dirname "$0")/.." && pwd); export W; export G=$W/vulkan-prototype/game
one(){ c=${1%%:*}; n=${1#*:}; [ "$n" = "$1" ] && n=1; d=$W/claude-pgo3/rq/$c-$n; mkdir -p $d; cd $G
  VCPROFILE_PATH="$(cygpath -w $d)" PS2X_GS_THREAD=1 PS2X_GS_WORKERS=$n PS2X_GS_QUEUE=512 PS2X_GS_SMALL_RUN_PIXELS=2048 PS2X_GS_VULKAN_BATCH=0 PS2X_TRAIN_REPLAY="$(cygpath -m $W/claude-stab/cap-$c.bin)" timeout 900 ./ps2EntryRunner.vulkan-pgo3train.exe > $d/out.txt 2>&1
  echo "$1 exit $? $(grep -a train-replay $d/out.txt) $(ls $d/*.pgc 2>/dev/null | wc -l) file"; }; export -f one
i=0; for a in "$@"; do echo "$a $i"; i=$((i+1)); done | xargs -P 1 -L 1 bash -c 'one "$0" "$1"'
