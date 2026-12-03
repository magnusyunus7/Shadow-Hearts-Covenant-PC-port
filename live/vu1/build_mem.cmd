@echo off
rem Recompiles only mem\PS2_MEMORY.obj (same flags as build_vuaot.py). Relink with build_vuaot.cmd / build_trace.cmd.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
pushd "%~dp0mem"
cl /I"%~dp0..\vulkan-prototype\game" @"%~dp0..\vulkan-prototype\game\PS2_MEMORY.rsp"
set rc=%ERRORLEVEL%
popd
exit /b %rc%
