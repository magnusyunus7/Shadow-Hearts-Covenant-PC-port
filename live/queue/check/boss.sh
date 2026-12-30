#!/bin/bash
# boss.sh <tag> <exe name> <secs> <extra env> [trace]: replays the walk into the final boss on a copy of the save
W=${SHC_WORK:?folder with the claude-* folders}; D=$W/claude-boss; G=$W/vulkan-prototype/game; cd $W/claude-stab
tasklist | grep -iE "ps2Entry|cs2" && { echo "a game is running, stopping"; exit 1; }
sv="$(cygpath -w $D/saves/mc0/BASLUS-21041-SH2/SH2-002)"; pad="$(cygpath -w $W/claude-stab/boss.pad)"
powershell -NoProfile -ExecutionPolicy Bypass -Command "& .\\soak4.ps1 -secs $3 -saves 1 -tag $1 -savefile '$sv' -padfile '$pad' -exe ps2EntryRunner.vulkan-$2.exe -launcher run-$2-test.cmd -extra 'PS2X_ERROR_BOX=0;PS2X_START_DISC=2;$4'" 2>&1 | tr -d '\000\r' | cut -c1-200 > $D/$1.txt & J=$!
if [ -n "$5" ]; then P=; for n in $(seq 1 60); do sleep 1; P=$(tasklist //FO CSV //NH 2>/dev/null | grep -i "ps2EntryRunner" | head -1 | cut -d, -f2 | tr -d '"'); [ -n "$P" ] && break; done
 sleep 125; $W/claude-shatter2/thrtrace.exe $P 75 "$(cygpath -w $G/bench/run.log)" "$(cygpath -w $D/$1)" "$(cygpath -w $G/bench/run.out)" > /dev/null; fi
wait $J; cp $G/bench/run.out $D/$1.run.out; cat $D/$1.txt
echo "speed: $(grep -a 'frame:rate' $1-1.run.log | sed -n '27,50p' | grep -oE 'guest_vblank_per_s=[0-9]+' | cut -d= -f2 | tr '\n' ' ')"
