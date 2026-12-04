@echo off
setlocal
rem Same as run-gsraster-test.cmd (fast GS rasteriser on top of the syncpath build) plus smooth
rem sound when the game runs slower than real time (claude-audio). The emulated sound chip makes
rem sound at the game's speed; in battle that is about a third of real time, so the old output
rem played short bursts with gaps. This build stretches that sound to fill real time at the same
rem pitch. When the game keeps up, the sound is passed through unchanged (about 0.15 s of
rem buffering). Audio stats go to the run log every 2 s ("[audio] ..." lines).
rem   run-audio-test.cmd               stretch on
rem   run-audio-test.cmd --no-fix      old sound output (same fast rasteriser), for A/B
rem   run-audio-test.cmd --verify-key  plus the VU1 self-check while F8 is on (slow)
set "PS2X_AUDIO_STRETCH="
if /i "%~1"=="--no-fix" set "PS2X_AUDIO_STRETCH=0"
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
set "PS2X_FNHOOK="
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-audio.exe"
echo Audio stretch runner. PS2X_AUDIO_STRETCH=%PS2X_AUDIO_STRETCH% (0 = old sound output)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
