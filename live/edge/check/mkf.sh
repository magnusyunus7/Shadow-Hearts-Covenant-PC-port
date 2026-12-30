#!/bin/bash
# mk4.sh: all patches, both objects, new4.exe and pnew4.exe (paced)
cd "$(dirname "$0")"; r() { cmd //c '.\run4.cmd' "$@" 2>&1 | grep -v "vswhere\|operable" ; }
py -3.11 -I ../claude-swring/patch_race.py ../claude-wake/GS_FRONTEND_swarm2.cpp src/r0.cpp && py -3.11 -I patch_skip.py src/r0.cpp src/s1.cpp && py -3.11 -I patch_align.py src/s1.cpp src/s2.cpp && py -3.11 -I patch_adapt.py src/s2.cpp src/GS_FRONTEND_adapt.cpp || exit 1
r front src/GS_FRONTEND_adapt.cpp front; r link o4/front.obj o4/cpu.obj new4; r link o4/front.obj o4/cpu.obj pnew4 pace; echo DONE
r front src/r0.cpp r0; r link o4/r0.obj ../claude-pgo4/src/cpu/GS_CPU_BACKEND.obj base5; r link o4/r0.obj ../claude-pgo4/src/cpu/GS_CPU_BACKEND.obj pbase5 pace; echo DONE5
