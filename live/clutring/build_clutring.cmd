@echo off
rem build_clutring.cmd [--no-bench]: see build_clutring.py.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I build_clutring.py %*
exit /b %ERRORLEVEL%
