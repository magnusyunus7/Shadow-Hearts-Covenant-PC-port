@echo off
rem Builds ps2EntryRunner.vulkan-stickfix.exe (entryfix build + full-range diagonal stick pushes).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
py -3.13 -I "%~dp0build_stickfix.py"
