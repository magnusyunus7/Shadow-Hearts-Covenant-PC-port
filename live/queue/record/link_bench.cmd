@echo off
rem link_bench.cmd <frontend.obj> <backend.obj> <out-name> : links an offline gsbench (claude-gstitle's
rem gsbench.obj) against the given GS frontend and CPU backend objects. %4 = /GENPROFILE or /USEPROFILE, profile in oldprof.pgd
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "WORK=%~dp0.."
set "PROTO=%WORK%\vulkan-prototype"
set "shcBuild=C:\shc\port\out\dbg"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
link /nologo /LTCG %4 /PGD:oldprof.pgd /FORCE:MULTIPLE /OUT:%3.exe /MAP:%3.map "%~1" "%WORK%\claude-gstitle\gsbench.obj" "%PROTO%\batched\gpu_replay.obj" "%~2" "%PROTO%\game\PS2_GS_MEMORY.obj" "%PROTO%\game\vk_loader.lib" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib > link-%3.log 2>&1
if errorlevel 1 (findstr /i "error" link-%3.log & exit /b 1)
echo built %3.exe
