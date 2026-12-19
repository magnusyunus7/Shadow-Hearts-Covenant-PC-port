#!/bin/bash
# aimtest.sh <mode> <tries> <tag>: hop run of the aimed build with PS2X_IOP_IRQ_GATE=<mode>; closes its own game if it froze.
cd "$(dirname "$0")"
DWELL=2 py -3.11 -I hop.py $3 ps2EntryRunner.vulkan-irqaim.exe run-irqaim-test.cmd he0/maps-hop2.txt 0 $2 "PS2X_ERROR_BOX=0;PS2X_IOP_IRQ_GATE=$1" > he0/$3.out 2>&1
echo "mode $1: exit $?  $(date +%T)"
grep -aE "FROZEN|jumps|no jump|ended|thread  2" he0/$3.out | tail -5 | cut -c1-170
tr -d '\000' < ../vulkan-prototype/game/bench/run.log > he0/$3.txt
grep -aE "RUNNING|what=00028|for too long|interrupts-off stretches" he0/$3.txt | tail -5 | cut -c1-170
echo "hits by place:"; grep -a "RUNNING" he0/$3.txt | grep -o "ra=[0-9a-f]*" | sort | uniq -c
P=$(grep -ao "KEPT pid [0-9]*" he0/$3.out | tail -1 | awk '{print $3}')
if [ -n "$P" ]; then taskkill //PID $P //F; for i in $(seq 15); do tasklist | grep -qi ps2Entry || break; sleep 1; done; fi
