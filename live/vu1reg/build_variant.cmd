@echo off
rem build_variant.cmd <programs.cpp> <outname> [main.obj]
rem Builds <outname>.exe: replay/test runner (or fuzz runner) with the AOT core
rem and the given translated programs.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
set "progs=%~1"
set "out=%~2"
set "MAINOBJ=%~3"
if "%MAINOBJ%"=="" set "MAINOBJ=test_decode_replay.obj"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
if not exist "obj-%out%" mkdir "obj-%out%"
cl /nologo /c /O2 /GL /Zi /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fo"obj-%out%\\" /Fd"obj-%out%\vc.pdb" /I . /I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "C:\shc\port\ps2xTest\include" /I "%shcBuild%\_deps\raylib-src\src" vu_core.cpp "%shcRuntime%\src\lib\vu\ps2_vu1_upper.cpp" "%shcRuntime%\src\lib\vu\ps2_vu1_lower.cpp"
if errorlevel 1 exit /b 1
cl /nologo /c /O2 /Zi /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fd"obj-%out%progs.pdb" /Fo"obj-%out%\\" /I . /I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "%shcBuild%\_deps\raylib-src\src" "%progs%"
if errorlevel 1 exit /b 1
for %%F in ("%progs%") do set "progobj=%%~nF.obj"
link /nologo /DEBUG /FORCE:MULTIPLE /LTCG /OUT:%out%.exe %MAINOBJ% ps2_vu1_tests.obj "obj-%out%\vu_core.obj" "obj-%out%\%progobj%" "obj-%out%\ps2_vu1_upper.obj" "obj-%out%\ps2_vu1_lower.obj" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib
if errorlevel 1 exit /b 1
echo Built %out%.exe
