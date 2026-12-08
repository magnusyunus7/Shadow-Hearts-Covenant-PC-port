@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
py -3.13 -I "%~dp0build_menusprite.py"
exit /b %ERRORLEVEL%
