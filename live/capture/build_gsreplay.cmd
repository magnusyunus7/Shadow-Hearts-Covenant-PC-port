@echo off
rem Builds gsreplay.exe with the live GS frontend (claude-mtvu\GS_FRONTEND.obj).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "WORK=%~dp0.."
set "PROTO=%WORK%\vulkan-prototype"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
cl /nologo /c /O2 /MD /EHsc /std:c++20 /I"%PROTO%\batched" /I"%shcRuntime%\include" /I"%shcRuntime%\src\lib\Kernel" /I"C:\shc\port\ps2xIOP\include" /I"%shcBuild%\_deps\raylib-src\src" gsreplay.cpp
if errorlevel 1 exit /b 1
link /nologo /LTCG /FORCE:MULTIPLE /OUT:gsreplay.exe "%WORK%\claude-mtvu\GS_FRONTEND.obj" gsreplay.obj "%PROTO%\batched\gpu_replay.obj" "%PROTO%\game\GS_CPU_BACKEND.obj" "%PROTO%\game\PS2_GS_MEMORY.obj" "%PROTO%\game\vk_loader.lib" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib > link-replay.log
if errorlevel 1 (type link-replay.log & exit /b 1)
echo built gsreplay.exe
