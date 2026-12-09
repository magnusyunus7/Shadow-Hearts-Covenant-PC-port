@echo off
rem Builds ps2EntryRunner.vulkan-vu1reg.exe and run-vu1reg-test.cmd (build_vu1reg.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_vu1reg.py
exit /b %ERRORLEVEL%
