@echo off
rem try.cmd <programs.cpp> <name> [rounds]: replay build of the given programs, compared with rds5b.exe.
cd /d "%~dp0"
call "%~dp0build_variant.cmd" %1 %2 > build-%2.log 2>&1 || (findstr /i "error" build-%2.log & exit /b 1)
cd /d "%~dp0"
set "R=%3"
if "%R%"=="" set "R=60"
py -3.11 -I compare.py rds5b.exe %2.exe %R% > cmp-%2.log 2>&1
type cmp-%2.log
