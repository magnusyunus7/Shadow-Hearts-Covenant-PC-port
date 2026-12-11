@echo off
rem Builds ps2EntryRunner.vulkan-newprog.exe and run-newprog-test.cmd (build_newprog.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I build_newprog.py
exit /b %ERRORLEVEL%
