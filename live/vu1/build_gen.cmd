@echo off
rem Builds aot_gen.exe (the translator; uses the interpreter's decoder).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "rt=C:\shc\port\ps2xRuntime"
set "shcBuild=C:\shc\port\out\dbg"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
if not exist obj-gen mkdir obj-gen
cl /nologo /c /O2 /Zi /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fo"obj-gen\\" /Fd"obj-gen\vc.pdb" /I . /I %rt%\include /I %rt%\src\lib\Kernel /I %rt%\src\lib\vu /I C:\shc\port\ps2xIOP\include /I %shcBuild%\_deps\raylib-src\src aot_gen.cpp gen_core.cpp empty_programs.cpp gen_upper.cpp gen_lower.cpp
if errorlevel 1 exit /b 1
link /nologo /DEBUG /FORCE:MULTIPLE /OUT:aot_gen.exe obj-gen\aot_gen.obj obj-gen\gen_core.obj obj-gen\empty_programs.obj obj-gen\gen_upper.obj obj-gen\gen_lower.obj "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib
if errorlevel 1 exit /b 1
echo Built aot_gen.exe
