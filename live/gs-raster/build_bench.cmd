@echo off
rem Builds GS_CPU_BACKEND.obj from this folder's GS_CPU_BACKEND.cpp (same flags as the live object,
rem plus %EXTRA_CL% if set) and gsbench.exe linked against it and the live GS frontend.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
set "WORK=%~dp0.."
set "PROTO=%WORK%\vulkan-prototype"
if not defined GPU_OBJ set "GPU_OBJ=%PROTO%\batched\gpu_replay.obj"
set "shcBuild=C:\shc\port\out\dbg"
set "shcRuntime=C:\shc\port\ps2xRuntime"
set "shcLib=%shcBuild%\ps2xRuntime\Release"
set "shcAv=%shcBuild%\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin"
cl /I"%PROTO%\textured" @"%PROTO%\textured\GS_CPU_BACKEND.rsp" %EXTRA_CL% > build-obj.log 2>&1
if errorlevel 1 (type build-obj.log & exit /b 1)
if not exist gsbench.obj (
  cl /nologo /c /O2 /MD /EHsc /std:c++20 /I"%PROTO%\batched" /I"%shcRuntime%\include" /I"%shcRuntime%\src\lib\Kernel" /I"C:\shc\port\ps2xIOP\include" /I"%shcBuild%\_deps\raylib-src\src" gsbench.cpp > build-bench.log 2>&1
  if errorlevel 1 (type build-bench.log & exit /b 1)
)
link /nologo /LTCG /FORCE:MULTIPLE /OUT:gsbench.exe /MAP:gsbench.map "%WORK%\claude-mtvu\GS_FRONTEND.obj" gsbench.obj "%PROTO%\batched\gpu_replay.obj" GS_CPU_BACKEND.obj "%PROTO%\game\PS2_GS_MEMORY.obj" "%PROTO%\game\vk_loader.lib" "%shcLib%\ps2_runtime.lib" "%shcLib%\rlImGui.lib" "%shcLib%\imgui.lib" "%shcBuild%\ps2xIOP\Release\ps2_iop.lib" "%shcBuild%\_deps\raylib-build\raylib\Release\raylib.lib" "%shcAv%\avcodec.lib" "%shcAv%\avformat.lib" "%shcAv%\avutil.lib" "%shcAv%\swresample.lib" "%shcAv%\swscale.lib" bcrypt.lib secur32.lib ws2_32.lib user32.lib advapi32.lib ole32.lib shell32.lib opengl32.lib glu32.lib winmm.lib gdi32.lib winspool.lib uuid.lib comdlg32.lib dbghelp.lib > link-bench.log 2>&1
if errorlevel 1 (findstr /i "error" link-bench.log & exit /b 1)
echo built gsbench.exe
