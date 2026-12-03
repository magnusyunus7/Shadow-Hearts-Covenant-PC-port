@echo off
setlocal
rem Same as run-vufast-test.cmd, with the game's VU1 programs translated to native code (claude-vuaot).
rem   run-vuaot-test.cmd             normal (translated VU1 programs on)
rem   run-vuaot-test.cmd --no-aot    translated programs off (same as the vufast build)
rem   run-vuaot-test.cmd --dump      also save VU1 programs that have no translation yet
rem                                  (to vu1-aot-missing.bin, for the next translation pass)
rem   run-vuaot-test.cmd --verify    slow self-check: every VU1 program also runs on the interpreter;
rem                                  differences are logged and saved to vu1-aot-verify.bin
rem   run-vuaot-test.cmd --verify-key  same check, but only while switched on with F8 (in the game
rem                                  window); the game runs at full speed while it is off
rem   run-vuaot-test.cmd --old-clock  game clock as before Dec 3 (GS revision 0: clock 4.5x fast, battle ring too fast)
rem   run-vuaot-test.cmd --emu-clock  correct 1 kHz game clock, but not sped up when the emulator runs slow
rem                                  (default: the clock keeps real time, up to 6x, so motion is not slow-motion)
rem   run-vuaot-test.cmd --trace     diagnostic build: F7 logs which game functions run for 60 frames
rem                                  and F6 saves 12 frames of RAM (ring probe) to capturesing-*.ram
rem   run-vuaot-test.cmd --vu-exact  original VU1 register model (translation off too)
rem   run-vuaot-test.cmd --off       VU1 thread off (VU1 back on the game thread; translation stays on)
rem   run-vuaot-test.cmd --strict    VU1 thread on, but the game waits for it on every IO/VU/GS access
rem   run-vuaot-test.cmd --vu1-sample  press F6 in a busy scene (e.g. battle): saves 96 VU1 program runs
rem                                  to battle-vu1.bin for offline speed tests
rem                                  (translation is off for the whole run, so it plays slower)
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
if /i "%~1"=="--old-clock" set "PS2X_GS_CSR_REV=0"
if /i "%~1"=="--old-clock" set "PS2X_EE_TIMER_REALTIME=0"
if /i "%~1"=="--emu-clock" set "PS2X_EE_TIMER_REALTIME=0"
if /i "%~1"=="--vu1-sample" set "PS2X_VU1_KEY_SAMPLE=%~dp0battle-vu1.bin"
if /i "%~1"=="--no-aot" set "PS2X_VU1_AOT=0"
if /i "%~1"=="--dump" set "PS2X_VU1_AOT_DUMP=%~dp0vu1-aot-missing.bin"
if /i "%~1"=="--verify" set "PS2X_VU1_AOT_VERIFY=%~dp0vu1-aot-verify.bin"
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY=%~dp0vu1-aot-verify.bin"
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY_KEY=1"
if /i "%~1"=="--vu-exact" set "PS2X_VU1_FAST=0"
if /i "%~1"=="--off" set "PS2X_MTVU=0"
if /i "%~1"=="--strict" set "PS2X_MTVU_STRICT=1"
set "PS2X_FNHOOK="
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vuaot.exe"
if /i "%~1"=="--trace" set "PS2X_FNHOOK=1"
if /i "%~1"=="--trace" set "PS2X_RING_DIR=%~dp0captures"
if /i "%~1"=="--trace" set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vuaot-trace.exe"
echo VU1 translated-programs runner. Options: PS2X_VU1_AOT=%PS2X_VU1_AOT% PS2X_VU1_AOT_DUMP=%PS2X_VU1_AOT_DUMP% PS2X_VU1_AOT_VERIFY=%PS2X_VU1_AOT_VERIFY% PS2X_VU1_FAST=%PS2X_VU1_FAST% PS2X_MTVU=%PS2X_MTVU% PS2X_MTVU_STRICT=%PS2X_MTVU_STRICT% PS2X_VU1_KEY_SAMPLE=%PS2X_VU1_KEY_SAMPLE%
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
