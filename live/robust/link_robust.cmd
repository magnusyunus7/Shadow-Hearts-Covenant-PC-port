@echo off
rem link_robust.cmd: links ps2EntryRunner.vulkan-robust.exe (link_robust.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I link_robust.py
exit /b %ERRORLEVEL%
