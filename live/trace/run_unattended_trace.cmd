@echo off
rem run_unattended.cmd <log> <card mc0 folder> [extra NAME=VALUE pairs are set by the caller]
rem Runs the vuaot game build with the launcher's settings but its own log and memory card copy.
setlocal
set "game=%~dp0..\vulkan-prototype\game"
set "PS2X_VULKAN_MC_ROOT=%~2"
set "PS2X_CD_IMAGE=C:\shc\iso\Shadow Hearts - Covenant (USA) (Disc 1).iso"
set "PS2X_GS_VULKAN=amd"
set "PS2X_GS_THREAD=1"
set "PS2X_GS_WORKERS=8"
set "PS2X_FRAME_RATE_LOG=1"
set "PS2X_GS_QUEUE=512"
pushd "C:\shc\port" || exit /b 2
"%game%\ps2EntryRunner.vulkan-vuaot-trace.exe" "C:\shc\extracted\disc1\SLUS_210.41" > "%~1" 2>&1
set "rc=%ERRORLEVEL%"
popd
exit /b %rc%
