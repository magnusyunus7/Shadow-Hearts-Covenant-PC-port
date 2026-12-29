@echo off
rem link_dll.cmd <backend.obj> <name>
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "WORK=%~dp0.."
set "PROTO=%WORK%\vulkan-prototype"
set "shcBuild=C:\shc\port\out\dbg"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
link /nologo /DLL /LTCG /CGTHREADS:2 /FORCE:MULTIPLE /IMPLIB:%2.lib /OUT:%2.dll glue.obj "%~1" "%PROTO%\batched\gpu_replay.obj" "%PROTO%\game\PS2_GS_MEMORY.obj" "%PROTO%\game\vk_loader.lib" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib > link-%2.log 2>&1
if errorlevel 1 (findstr /i "error" link-%2.log & exit /b 1)
echo built %2.dll
