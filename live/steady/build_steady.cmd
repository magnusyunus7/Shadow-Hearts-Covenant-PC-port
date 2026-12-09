@echo off
rem Builds ps2EntryRunner.vulkan-steady.exe over the smooth build: flip queue in the GS frontend
rem (patch_flipq.py), frame statistics and optional display pacing in the runtime (patch_frames.py),
rem source flip statistics and opt-in vblank pacing in the scheduler (patch_sched.py); writes
rem run-steady-test.cmd (build_steady.py).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
py -3.13 -I build_steady.py
exit /b %ERRORLEVEL%
