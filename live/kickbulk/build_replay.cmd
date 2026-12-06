@echo off
rem Builds two VU1 replay runners with claude-vu1v2's translated programs (s5.cpp), same objects and
rem flags as claude-vu1v2\build_variant.cmd: rdbase.exe with claude-vuaot\vu_core.cpp (the live core)
rem and rdkick.exe with this folder's vu_core.cpp (patch_kickbulk.py). compare_kick.py compares them.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
py -3.13 -I patch_kickbulk.py
if errorlevel 1 exit /b 1
set "V2=%~dp0..\claude-vu1v2"
set "VA=%~dp0..\claude-vuaot"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
set "INC=/I "%shcRuntime%\include" /I "%shcRuntime%\src\lib\Kernel" /I "%shcRuntime%\src\lib\vu" /I "C:\shc\port\ps2xIOP\include" /I "C:\shc\port\ps2xTest\include" /I "%shcBuild%\_deps\raylib-src\src""
for %%D in (obj-base obj-kick obj-progs) do if not exist %%D mkdir %%D
cl /nologo /c /O2 /GL /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fo"obj-kick\\" /I "%VA%" %INC% vu_core.cpp "%shcRuntime%\src\lib\vu\ps2_vu1_upper.cpp" "%shcRuntime%\src\lib\vu\ps2_vu1_lower.cpp"
if errorlevel 1 exit /b 1
cl /nologo /c /O2 /GL /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fo"obj-base\\" /I "%VA%" %INC% "%VA%\vu_core.cpp"
if errorlevel 1 exit /b 1
if not exist obj-progs\s5.obj cl /nologo /c /O2 /bigobj /arch:AVX2 /fp:precise /MD /EHsc /std:c++20 /Fo"obj-progs\\" /I "%V2%" %INC% "%V2%\s5.cpp"
if errorlevel 1 exit /b 1
set "LIBS="%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib"
link /nologo /FORCE:MULTIPLE /LTCG /OUT:rdbase.exe "%V2%\test_decode_replay.obj" "%V2%\ps2_vu1_tests.obj" obj-base\vu_core.obj obj-progs\s5.obj obj-kick\ps2_vu1_upper.obj obj-kick\ps2_vu1_lower.obj %LIBS%
if errorlevel 1 exit /b 1
link /nologo /FORCE:MULTIPLE /LTCG /OUT:rdkick.exe "%V2%\test_decode_replay.obj" "%V2%\ps2_vu1_tests.obj" obj-kick\vu_core.obj obj-progs\s5.obj obj-kick\ps2_vu1_upper.obj obj-kick\ps2_vu1_lower.obj %LIBS%
if errorlevel 1 exit /b 1
echo Built rdbase.exe rdkick.exe
