@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /c /O2 /MD /EHsc /std:c++20 /IC:\shc\port\ps2xRuntime\include glue.cpp > glue.log 2>&1 || (type glue.log & exit /b 1)
for %%n in (tight count p1 p2 p3) do (
  if exist ..\claude-stab\QUIET (echo QUIET & exit /b 2)
  cl /I"%~dp0..\vulkan-prototype\textured" @b_%%n.rsp /arch:AVX2 > b_%%n.log 2>&1 || (findstr /c:"error" b_%%n.log & exit /b 1)
  echo compiled %%n
)
