@echo off
rem Compiles the claude-robust objects only (no link): build_robust.py.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I build_robust.py %*
exit /b %ERRORLEVEL%
