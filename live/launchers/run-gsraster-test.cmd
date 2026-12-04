@echo off
setlocal
rem Same as run-syncpath-test.cmd (shatter fix, sceGsSyncPath speed-up, F9 keeps the last 90
rem flips) plus a faster GS rasteriser (claude-gsraster): triangles, sprites, texture uploads and
rem CLUT loads in the common formats compute VRAM addresses directly, and the parallel draw
rem threads read textures straight from VRAM instead of copying 8 KB pages. The pixels written
rem are the same as before (checked against the old rasteriser on every saved capture).
rem Also: the in-place 128x128 sprite passes that had to be drawn on one thread are split across
rem the draw threads, CT24 textures and 4-bit texture uploads have fast paths (same pixels).
rem   run-gsraster-test.cmd               fast rasteriser on
rem   run-gsraster-test.cmd --no-fix      old rasteriser (for A/B, run-syncpath-test.cmd is the
rem                                       better baseline)
rem   run-gsraster-test.cmd --verify-key  plus the VU1 self-check while F8 is on (slow;
rem                                       differences are saved to vu1-aot-verify.bin)
set "PS2X_GS_FASTRAST="
if /i "%~1"=="--no-fix" set "PS2X_GS_FASTRAST=0"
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
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsraster.exe"
echo GS raster runner. PS2X_GS_FASTRAST=%PS2X_GS_FASTRAST% (0 = old rasteriser)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
