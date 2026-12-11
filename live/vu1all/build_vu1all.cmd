@echo off
rem Builds ps2EntryRunner.vulkan-vu1all.exe and run-vu1all-test.cmd (build_vu1all.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.11 -I build_vu1all.py
exit /b %ERRORLEVEL%
