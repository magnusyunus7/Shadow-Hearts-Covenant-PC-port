@echo off
setlocal

set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-vu-test.exe"
set "SHC_GUEST_ELF=C:\shc\extracted\disc1\SLUS_210.41"
set "SHC_RUN_LOG=C:\shc\research\run.log"
set "PS2X_VULKAN_MC_ROOT=%~dp0test-card\mc0"
set "PS2X_BATTLE_CALLBACK_CAPTURE="
set "PS2X_SHC_BATTLE_ASSIST="
set "PS2X_SHC_BATTLE_STALL_CAPTURE="
if /i "%~1"=="--battle-probe" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-battle-test.exe"
    set "PS2X_BATTLE_CALLBACK_CAPTURE=%~dp0blessed-light.blc"
)
if /i "%~1"=="--ring-test" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-ring-test.exe"
    set "PS2X_BATTLE_CALLBACK_CAPTURE=%~dp0blessed-light.blc"
)
if /i "%~1"=="--assist" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-assist-test.exe"
    set "PS2X_SHC_BATTLE_ASSIST=1"
    set "PS2X_BATTLE_CALLBACK_CAPTURE=%~dp0blessed-light.blc"
)
if /i "%~1"=="--blessed-probe" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-blessed-test.exe"
    set "PS2X_SHC_BATTLE_ASSIST=1"
    set "PS2X_BATTLE_CALLBACK_CAPTURE=%~dp0blessed-light.blc"
    set "PS2X_SHC_BATTLE_STALL_CAPTURE=%~dp0blessed-light-stall.ram"
)
if /i "%~1"=="--smoke" (
    set "SHC_RUN_LOG=%~dp0launcher-smoke.log"
    set "PS2X_VULKAN_MC_ROOT=%~dp0smoke-card\mc0"
)

set "PS2X_CD_IMAGE=C:\shc\iso\Shadow Hearts - Covenant (USA) (Disc 1).iso"
set "PS2X_GS_VULKAN=amd"
set "PS2X_GS_THREAD=1"
set "PS2X_GS_WORKERS=8"
set "PS2X_FRAME_RATE_LOG=1"
set "PS2X_PROFILE="
set "SHC_CAPTURE_LABEL=gameplay"
if /i "%~1"=="--smoke" set "SHC_CAPTURE_LABEL=smoke"
set "PS2X_VU1_SAMPLE_DUMP="
set "PS2X_FNTRACE="
set "PS2X_SIFDIAG="
set "PS2X_GS_SMALL_RUN_PIXELS="
set "PS2X_GS_QUEUE="
set "PS2X_GS_VULKAN_BATCH="
set "PS2X_GS_PARSTATS="
set "PS2X_SHC_SHATTER_TRACE="
set "PS2X_SHC_BATTLE_EXIT_CAPTURE="
set "SHC_TEST_MODE=%~1"
if /i "%SHC_TEST_MODE%"=="--boss-probe" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--domremy-capture" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--domremy-perf" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--domremy-queue" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--domremy-vu" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--dialogue-test" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--dialogue-vu" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--soul-charge-test" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--fusion-test" set "SHC_TEST_MODE=--perf-test"
if /i "%SHC_TEST_MODE%"=="--perf-test" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-shatter-test.exe"
    set "PS2X_SHC_BATTLE_ASSIST=1"
    set "PS2X_BATTLE_CALLBACK_CAPTURE=%~dp0blessed-light.blc"
    set "PS2X_SHC_BATTLE_STALL_CAPTURE=%~dp0blessed-light-stall.ram"
    set "PS2X_GS_SMALL_RUN_PIXELS=2048"
    set "PS2X_GS_VULKAN_BATCH=0"
    set "PS2X_GS_PARSTATS=1"
    set "PS2X_SHC_SHATTER_TRACE=1"
    set "PS2X_PROFILE=%~dp0perf-checkpoint.prof"
)
if /i "%~1"=="--boss-probe" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-victory-fade.exe"
    set "PS2X_SHC_BATTLE_EXIT_CAPTURE=%~dp0gargoyle-exit.bex"
)

if /i "%~1"=="--domremy-capture" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-domremy-capture.exe"
    set "SHC_CAPTURE_LABEL=domremy-field"
    set "PS2X_VU1_SAMPLE_DUMP=%~dp0domremy-vu1.bin"
)

if /i "%~1"=="--domremy-queue" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--domremy-vu" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--dialogue-test" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--dialogue-vu" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--soul-charge-test" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--fusion-test" set "PS2X_GS_QUEUE=512"
if /i "%~1"=="--domremy-perf" goto :domremyPerf
if /i "%~1"=="--domremy-queue" goto :domremyPerf
if /i "%~1"=="--domremy-vu" goto :domremyPerf
if /i "%~1"=="--dialogue-test" goto :domremyPerf
if /i "%~1"=="--dialogue-vu" goto :domremyPerf
if /i "%~1"=="--soul-charge-test" goto :domremyPerf
if /i "%~1"=="--fusion-test" goto :domremyPerf
goto :validate
:domremyPerf
set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-domremy-capture.exe"
if /i "%~1"=="--domremy-vu" set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-domremy-fmac.exe"
if /i "%~1"=="--dialogue-test" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-domremy-fmac.exe"
    set "SHC_CAPTURE_LABEL=domremy-dialogue"
)
if /i "%~1"=="--dialogue-vu" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-dialogue-vu.exe"
    set "SHC_CAPTURE_LABEL=domremy-dialogue-vu"
)
if /i "%~1"=="--soul-charge-test" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-soul-charge.exe"
    set "SHC_CAPTURE_LABEL=soul-charge"
)
if /i "%~1"=="--fusion-test" (
    set "SHC_TEST_RUNNER=%~dp0ps2EntryRunner.vulkan-fusion.exe"
    set "SHC_CAPTURE_LABEL=fusion"
)
set "PS2X_BATTLE_CALLBACK_CAPTURE="
set "PS2X_SHC_BATTLE_STALL_CAPTURE="
set "PS2X_SHC_SHATTER_TRACE="

if defined SHC_RUNNER_OVERRIDE set "SHC_TEST_RUNNER=%SHC_RUNNER_OVERRIDE%"
:validate
if not exist "%SHC_TEST_RUNNER%" (
    echo Vulkan test executable missing: "%SHC_TEST_RUNNER%" 1>&2
    exit /b 2
)
if not exist "%SHC_GUEST_ELF%" (
    echo Guest ELF missing: "%SHC_GUEST_ELF%" 1>&2
    exit /b 2
)
if not exist "%PS2X_CD_IMAGE%" (
    echo Disc image missing: "%PS2X_CD_IMAGE%" 1>&2
    exit /b 2
)
if not exist "%PS2X_VULKAN_MC_ROOT%\BASLUS-21041-SH2\SH2-000" (
    echo Copied tower save missing: "%PS2X_VULKAN_MC_ROOT%" 1>&2
    exit /b 2
)

set "SHC_CAPTURE_DIR=%~dp0captures"
set "SHC_CAPTURE_ID="
for /f %%G in ('powershell.exe -NoProfile -NonInteractive -Command "[Guid]::NewGuid().ToString('N')"') do set "SHC_CAPTURE_ID=%%G"
if not defined SHC_CAPTURE_ID (
    echo Cannot generate an F9 capture name. 1>&2
    exit /b 2
)
set "PS2X_GSDUMP=%SHC_CAPTURE_DIR%\%SHC_CAPTURE_LABEL%-%SHC_CAPTURE_ID%.bin"
if /i "%~1"=="--check" (
    call :describe
    exit /b
)
if /i "%~1"=="--battle-probe" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if /i "%~1"=="--ring-test" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if /i "%~1"=="--assist" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if /i "%~1"=="--blessed-probe" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if /i "%~1"=="--smoke" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if /i "%SHC_TEST_MODE%"=="--perf-test" if /i "%~2"=="--check" (
    call :describe
    exit /b
)
if not "%~1"=="" if /i not "%~1"=="--smoke" if /i not "%~1"=="--battle-probe" if /i not "%~1"=="--ring-test" if /i not "%~1"=="--assist" if /i not "%~1"=="--blessed-probe" if /i not "%SHC_TEST_MODE%"=="--perf-test" exit /b 2

if not exist "%SHC_CAPTURE_DIR%\." mkdir "%SHC_CAPTURE_DIR%"
if not exist "%SHC_CAPTURE_DIR%\." (
    echo Cannot create F9 capture folder: "%SHC_CAPTURE_DIR%" 1>&2
    exit /b 2
)

pushd "C:\shc\port" || exit /b 2
call :describe >"%SHC_RUN_LOG%" 2>&1
if errorlevel 1 (
    popd
    exit /b 2
)
echo Radeon test running. Log: "%SHC_RUN_LOG%"
"%SHC_TEST_RUNNER%" "%SHC_GUEST_ELF%" >>"%SHC_RUN_LOG%" 2>&1
set "SHC_TEST_EXIT=%ERRORLEVEL%"
popd
exit /b %SHC_TEST_EXIT%

:describe
echo [launcher] runner="%SHC_TEST_RUNNER%"
echo [launcher] renderer=%PS2X_GS_VULKAN% threaded=%PS2X_GS_THREAD% workers=%PS2X_GS_WORKERS%
echo [launcher] test_card="%PS2X_VULKAN_MC_ROOT%"
echo [launcher] log="%SHC_RUN_LOG%"
if defined PS2X_BATTLE_CALLBACK_CAPTURE echo [launcher] battle_capture="%PS2X_BATTLE_CALLBACK_CAPTURE%"
if defined PS2X_SHC_BATTLE_ASSIST echo [launcher] battle_assist=%PS2X_SHC_BATTLE_ASSIST%
if defined PS2X_SHC_BATTLE_STALL_CAPTURE echo [launcher] battle_stall_capture="%PS2X_SHC_BATTLE_STALL_CAPTURE%"
if defined PS2X_GS_SMALL_RUN_PIXELS echo [launcher] small_raster_run_pixels=%PS2X_GS_SMALL_RUN_PIXELS% vulkan_batch=%PS2X_GS_VULKAN_BATCH%
if defined PS2X_SHC_SHATTER_TRACE echo [launcher] shatter_trace=%PS2X_SHC_SHATTER_TRACE%
if defined PS2X_SHC_BATTLE_EXIT_CAPTURE echo [launcher] battle_exit_capture="%PS2X_SHC_BATTLE_EXIT_CAPTURE%"
if defined PS2X_GSDUMP echo [launcher] gs_capture="%PS2X_GSDUMP%"
if defined PS2X_VU1_SAMPLE_DUMP echo [launcher] vu1_capture="%PS2X_VU1_SAMPLE_DUMP%"
if defined PS2X_GS_QUEUE echo [launcher] gs_queue=%PS2X_GS_QUEUE%
if defined PS2X_PROFILE echo [launcher] profile="%PS2X_PROFILE%"
exit /b 0
