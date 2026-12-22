#!/bin/bash
# merge.sh <folder> <weight of the captures>: puts the counts from play (pgc/, only the parts taken in an area, their files are larger) and from the
# captures (rq/) into <folder>/oldprof.pgd, and links the replay tool with it (gsbench-<folder>.exe) to measure it
W=$(cd "$(dirname "$0")/.." && pwd); cd $W; V="/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64"
d=claude-pgo3/$1; mkdir -p $d; cp vulkan-prototype/game/vu-gs-pgo3.pgd $d/oldprof.pgd
add(){ "$V/pgomgr.exe" /merge:$1 "$(cygpath -w "$2")" "$(cygpath -w $d/oldprof.pgd)" 2>&1 | grep -iE "error|warn"; }
for f in claude-pgo3/pgc/*.pgc; do [ $(stat -c %s "$f") -gt 1150000 ] && add 1 "$f"; done
add 1 claude-pgo3/pgc/s6-7.pgc   # one part from the menus
for f in claude-pgo3/rq/*/*.pgc; do add $2 "$f"; done
sed "s#gsprof#oldprof#; s#cd /d \"%~dp0\"#cd /d \"%~dp0$1\"#" claude-pgogs/link_bench.cmd > claude-pgo3/link_$1.cmd; w="$(cygpath -w "$W")"
cmd //c "claude-pgo3\\link_$1.cmd $w\\claude-lean\\GS_FRONTEND.obj $w\\claude-tlsfit\\GS_CPU_BACKEND.obj gsbench-$1 /USEPROFILE" 2>&1 | tail -1
