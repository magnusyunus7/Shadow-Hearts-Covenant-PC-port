@echo off
rem Builds the gy-seam exe (build.py): gy-entry plus the floor seam tolerance (seam_patch.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
py -3.11 "%~dp0build.py"
