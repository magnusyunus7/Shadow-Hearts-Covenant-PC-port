@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
py -3.13 -I "%~dp0build_trace.py" > "%~dp0build-trace.log" 2>&1
set "SHC_BUILD_EXIT=%ERRORLEVEL%"
type "%~dp0build-trace.log"
exit /b %SHC_BUILD_EXIT%
