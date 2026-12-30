#!/bin/bash
# qb.sh <mutation> <exe name> [cl options]: qtest with the queue cut out of the source, mutation 0 = as it is
cd "$(dirname "$0")"; while [ -e ../claude-stab/QUIET ]; do sleep 5; done; m=$1; o=$2; shift 2; mkdir -p q/$o; py -3.11 -I qx.py $m q/$o/queue.inc
printf '@echo off\r\ncall "C:\\Program Files (x86)\\Microsoft Visual Studio\\2022\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>&1\r\ncd /d "%%~dp0"\r\ncl /nologo /std:c++20 /EHsc /MD /O2 /arch:AVX2 /IC:\\shc\\port\\ps2xRuntime\\include /Iq\\%s %s qtest.cpp /Foq\\%s\\ /Fe%s.exe > q\\%s\\cl.log 2>&1\r\n' $o "$*" $o $o $o > qb.cmd
timeout 200 cmd //c '.\qb.cmd' || { grep -E "error|fatal" q/$o/cl.log | head -5; exit 1; }
