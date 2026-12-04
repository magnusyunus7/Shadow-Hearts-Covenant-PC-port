@echo off
setlocal
rem Diagnostic build (claude-exitloop): the audio build plus logging of the field trigger
rem zones (4FDA20/510D40) and the events they start (4FC970). PS2X_ZONE_LOG=0 turns it off.
rem Graveyard return fix: a story entry into GY_00_D records the map left, so the Graveyard exit
rem goes back to it instead of reloading the Graveyard. PS2X_GY_RETURN_FIX=0 turns it off.
rem Live probe: edit probe.txt while the game runs; results go to probe.log (see live_probe.h).
set "PS2X_AUDIO_STRETCH="
set "PS2X_AUDIO_TARGET_MS="
set "PS2X_AUDIO_STATS=1"
set "PS2X_SPU2_REALTIME="
set "PS2X_SPU2="
set "PS2X_GS_FASTRAST="
set "PS2X_GS_OWNPAR="
set "PS2X_GS_OWNPAR_MIN="
set "PS2X_GS_BAND_SHIFT="
set "PS2X_GS_GPU_MIN_PIXELS="
set "PS2X_SHC_SYNCPATH_NOWAIT="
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
set "PS2X_ZONE_LOG=1"
set "PS2X_PROBE_FILE=%~dp0probe.txt"
set "PS2X_PROBE_LOG=%~dp0probe.log"
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-exitloop.exe"
echo Exit-loop diagnostic runner: logs field trigger zones ([zone-*] lines in the run log)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
