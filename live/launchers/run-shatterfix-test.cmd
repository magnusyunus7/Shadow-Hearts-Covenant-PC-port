@echo off
setlocal
rem Same as run-vuaot-test.cmd (normal options) plus the battle-entry glass-shatter fix
rem (claude-shatterfix): the battle's "ready" signal is no longer lost when a battle loads
rem faster than on a PS2, so the shatter effect finishes (shards fly away at battle start)
rem instead of staying alive invisibly through the battle and the scenes after it, where it
rem overwrote the pause screen's picture (colorful garbage frame when skipping a cutscene).
rem F9 also keeps the last 90 display flips, like run-capture-test.cmd.
rem   run-shatterfix-test.cmd           fix on
rem   run-shatterfix-test.cmd --no-fix  fix off (same game behaviour as run-vuaot-test.cmd)
set "PS2X_SHC_SHATTER_SIGNAL="
if /i "%~1"=="--no-fix" set "PS2X_SHC_SHATTER_SIGNAL=0"
set "PS2X_GSDUMP_HISTORY=90"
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
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-shatterfix.exe"
echo Shatter-fix runner. PS2X_SHC_SHATTER_SIGNAL=%PS2X_SHC_SHATTER_SIGNAL% (0 = fix off)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
