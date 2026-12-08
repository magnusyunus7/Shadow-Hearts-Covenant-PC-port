@echo off
rem Builds ps2EntryRunner.vulkan-iopscan.exe (shard build + sound driver channel-scan skip).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
py -3.13 -I "%~dp0build_iopscan.py"
