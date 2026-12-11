@echo off
rem build_scan.cmd ^<programs.cpp^> ^<outname^> [skip]: scan_main.cpp with the given translated programs (skip = objects already built).
rem The AOT core and VU objects are claude-vu1reg obj-rdflpl (unchanged vu_core).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "R=%~dp0..\claude-vu1reg"
set "progs=%~1"
set "out=%~2"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
if not exist "obj-%out%" mkdir "obj-%out%"
cl /nologo /c /O2 /Zi /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fd"obj-%out%\progs.pdb" /Fo"obj-%out%\\" /I . /I "%R%" /I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "%shcBuild%\_deps\raylib-src\src" scan_main.cpp
if errorlevel 1 exit /b 1
if "%3"=="" cl /nologo /c /O2 /Zi /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fd"obj-%out%\progs.pdb" /Fo"obj-%out%\\" /I . /I "%R%" /I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "%shcBuild%\_deps\raylib-src\src" "%progs%"
if errorlevel 1 exit /b 1
for %%F in ("%progs%") do set "progobj=%%~nF.obj"
link /nologo /DEBUG /FORCE:MULTIPLE /LTCG /OUT:%out%.exe "obj-%out%\scan_main.obj" "%R%\obj-rdflpl\vu_core.obj" "obj-%out%\%progobj%" "%R%\obj-rdflpl\ps2_vu1_upper.obj" "%R%\obj-rdflpl\ps2_vu1_lower.obj" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib
if errorlevel 1 exit /b 1
echo Built %out%.exe
