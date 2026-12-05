@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
py -3.13 -I build_tickbudget.py > build-tickbudget.log 2>&1
set "rc=%ERRORLEVEL%"
findstr /i /c:"error" /c:"Built" build-tickbudget.log | findstr /v /i "LNK4006 LNK4088"
exit /b %rc%
