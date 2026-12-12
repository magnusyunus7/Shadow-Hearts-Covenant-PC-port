@echo off
rem link_ownz.cmd: links ps2EntryRunner.vulkan-ownz.exe (link_ownz.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I link_ownz.py
exit /b %ERRORLEVEL%
