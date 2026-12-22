#!/bin/bash
# soak.sh <exe> <tag> <secs> <extra env> <save[:disc]>...: random play on each save with the right disc
W=$(cd "$(dirname "$0")/.." && pwd); cd $W/claude-stab; X=$1 T=$2 S=$3 E=$4; shift 4
for a in "$@"; do i=${a%%:*}; d=${a#*:}; [ "$d" = "$a" ] && d=1
  py -3.11 -I ../claude-pgo3/mkpad_slow.py $((i+50)) $S $T-$i.pad
  powershell -NoProfile -ExecutionPolicy Bypass -Command "& .\\soak4.ps1 -secs $S -saves $i -tag $T -padfile '$(cygpath -w $W/claude-stab/$T-$i.pad)' -exe ps2EntryRunner.vulkan-$X.exe -launcher run-$X-test.cmd -extra 'PS2X_ERROR_BOX=0;PS2X_START_DISC=$d;$E'" 2>&1 | tr -d '\000\r' | cut -c1-240
  f=$T-$i.run.log; echo "   $(tr -d '\000' < $f | grep -aE 'heap-index\] check' | tail -1 | cut -c1-90) | stops $(tr -d '\000' < $f | grep -ac 'stop .* sent'), replies $(tr -d '\000' < $f | grep -ac 'reply for'), carried on $(tr -d '\000' < $f | grep -ac 'carried on')"
  grep -q "STOPPED" $W/claude-stab/$T.stop 2>/dev/null && break
done; echo "soak $T done"
