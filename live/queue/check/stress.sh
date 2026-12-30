#!/bin/bash
# stress.sh: qtest as it is, all settings
cd "$(dirname "$0")"; run() { while [ -e ../claude-stab/QUIET ]; do sleep 5; done; echo "== $1 | $2"; env $1 timeout 280 ./$3.exe $2 2>/dev/null | tail -1; echo "   exit ${PIPESTATUS[0]}"; }
run "PS2X_GS_QUEUE=16" "1500000 11 1" qtest
run "PS2X_GS_QUEUE=37" "600000 12 3" qtest
run "PS2X_GS_QUEUE=256" "1000000 13 1" qtest
run "PS2X_GS_QUEUE=37 PS2X_GS_FRONT_LEAN=0" "400000 14 1" qtest
run "PS2X_GS_QUEUE=37 PS2X_GS_CMD_POOL=0" "400000 15 2" qtest
run "PS2X_GS_QUEUE=37 PS2X_GS_REAP=0" "400000 16 1" qtest
run "PS2X_GS_QUEUE=37" "1000000 17 1" qtest
date; echo STRESSED
