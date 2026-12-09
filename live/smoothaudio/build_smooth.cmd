@echo off
rem Copies claude-iopscan\src, applies patch_smooth.py (steadier music tempo) and links
rem ps2EntryRunner.vulkan-smooth.exe over the darkbat build (build_smooth.py). build_test.cmd runs the
rem offline stretch test with the new and the old tempo control.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
xcopy /e /i /y /q "%~dp0..\claude-iopscan\src" "%~dp0src" >nul || exit /b 1
py -3.13 -I patch_smooth.py || exit /b 1
py -3.13 -I build_smooth.py
exit /b %ERRORLEVEL%
