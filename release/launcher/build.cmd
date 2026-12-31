@echo off
rem For work on the launcher alone (build.py builds it too): SHC-Launcher.exe in this folder. build.cmd test: also tests\SHC-Launcher-test.exe (checks can be
rem made to fail with SHCTEST_FAIL=windows,cpu,vulkan,runtime,ram,disk) and tests\DummyGame.exe.
setlocal
cd /d "%~dp0"
if not exist obj\t mkdir obj\t
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -version "[17.0,18.0)" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "CF=/nologo /std:c++20 /O1 /MT /W4 /EHsc /utf-8 /permissive- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00"
set "LIBS=user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib advapi32.lib dxgi.lib version.lib"
set "LF=/link /SUBSYSTEM:WINDOWS,6.01 /MANIFEST:NO /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /INCREMENTAL:NO"
rc /nologo /i src /fo obj\launcher.res src\launcher.rc || exit /b 1
cl %CF% /Foobj\ /FeSHC-Launcher.exe src\launcher.cpp src\iso.cpp src\report.cpp obj\launcher.res %LIBS% %LF% || exit /b 1
if /i not "%~1"=="test" exit /b 0
cl %CF% /DSHC_TEST_HOOKS /Foobj\t\ /Fetests\SHC-Launcher-test.exe src\launcher.cpp src\iso.cpp src\report.cpp obj\launcher.res %LIBS% %LF% || exit /b 1
cl /nologo /O1 /MT /EHsc /utf-8 /Foobj\ /Fetests\DummyGame.exe tests\dummygame.cpp user32.lib || exit /b 1
