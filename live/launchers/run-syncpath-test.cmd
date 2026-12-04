@echo off
setlocal
rem Same as run-shatterfix-test.cmd (battle-entry shatter fix, F9 keeps the last 90 flips) plus
rem a speed-up (claude-syncpath): the game's per-frame "wait until the GPU paths are idle" call
rem (sceGsSyncPath) no longer waits for the VU1 worker to finish everything queued. The answer
rem the game gets is the same as before; the game thread just stops idling while VU1 works, so
rem game logic and VU1 run side by side (the worker still stays at most 2 frames behind).
rem   run-syncpath-test.cmd           speed-up on
rem   run-syncpath-test.cmd --no-fix  speed-up off (same as run-shatterfix-test.cmd)
rem   run-syncpath-test.cmd --verify-key  speed-up on, plus the VU1 self-check while F8 is on (slow;
rem                                   differences are saved to vu1-aot-verify.bin)
set "PS2X_SHC_SYNCPATH_NOWAIT="
if /i "%~1"=="--no-fix" set "PS2X_SHC_SYNCPATH_NOWAIT=0"
set "PS2X_SHC_SHATTER_SIGNAL="
set "PS2X_GSDUMP_HISTORY=90"
set "PS2X_MTVU="
set "PS2X_MTVU_STRICT="
set "PS2X_MTVU_AHEAD="
set "PS2X_VU1_FAST="
set "PS2X_VU1_AOT="
set "PS2X_VU1_AOT_DUMP="
set "PS2X_VU1_AOT_VERIFY="
set "PS2X_VU1_AOT_VERIFY_KEY="
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY=%~dp0vu1-aot-verify.bin"
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY_KEY=1"
set "PS2X_VU1_KEY_SAMPLE="
set "PS2X_GS_CSR_REV="
set "PS2X_EE_TIMER_REALTIME="
set "PS2X_FNHOOK="
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-syncpath.exe"
echo Syncpath runner. PS2X_SHC_SYNCPATH_NOWAIT=%PS2X_SHC_SYNCPATH_NOWAIT% (0 = speed-up off) PS2X_VU1_AOT_VERIFY_KEY=%PS2X_VU1_AOT_VERIFY_KEY% (1 = F8 toggles the VU1 self-check)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
