#!/bin/bash
# planted.sh: does qtest find each planted mistake?
cd "$(dirname "$0")"; quiet() { while [ -e ../claude-stab/QUIET ]; do sleep 5; done; }
for m in $(seq $(py -3.11 -I qx.py -1 x)); do rm -f qbad.exe; bash qb.sh $m qbad | tr -d '\r'; quiet
 [ -e qbad.exe ] || { echo "   did not compile"; continue; }
 o=$(PS2X_GS_QUEUE=37 timeout 60 ./qbad.exe 200000 7 2>/dev/null); r=$?; echo "   exit $r: $(echo "$o" | tail -1 | cut -c1-140)"; done; date; echo PLANTED
