@echo off
rem Compiles the 877 stock game units with inline.h (compile.rsp from gen.py). Run detached; writes compile.done.
cd /d "%~dp0"
if not exist obj mkdir obj
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cl @compile.rsp > compile.log 2>&1
echo exit %ERRORLEVEL% > compile.done
