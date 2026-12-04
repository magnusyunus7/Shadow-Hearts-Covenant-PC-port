@echo off
setlocal
rem Same as run-vuaot-test.cmd (normal options), but F9 also saves the last few seconds of
rem frames (claude-capture): the GS VRAM and display registers at each of the last 90 display
rem flips go to game\captures\fusion-<id>_N.bin.flips (+ .flips.txt), about 360 MB per F9.
rem Use it for glitches too short to press F9 while they are on screen: press F9 within
rem ~5 seconds after the glitch (the game pauses for a moment while the files are written).
rem   run-capture-test.cmd            keep the last 90 flips
rem   run-capture-test.cmd --short    old two-flip history (no .flips file)
set "PS2X_GSDUMP_HISTORY=90"
if /i "%~1"=="--short" set "PS2X_GSDUMP_HISTORY=2"
set "PS2X_MTVU="
set "PS2X_MTVU_STRICT="
set "PS2X_VU1_FAST="
set "PS2X_VU1_AOT="
set "PS2X_VU1_AOT_DUMP="
set "PS2X_VU1_AOT_VERIFY="
set "PS2X_VU1_AOT_VERIFY_KEY="
set "PS2X_VU1_KEY_SAMPLE="
set "PS2X_GS_CSR_REV="
set "PS2X_EE_TIMER_REALTIME="
set "PS2X_FNHOOK="
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-capture.exe"
echo Capture runner: F9 keeps the last %PS2X_GSDUMP_HISTORY% display flips.
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
