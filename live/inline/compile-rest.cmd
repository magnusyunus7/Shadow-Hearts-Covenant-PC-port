@echo off
rem Compiles the units left in compile-rest.rsp (resume after an interrupted compile.cmd). Writes compile-rest.done.
cd /d "%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cl @compile-rest.rsp > compile-rest.log 2>&1
echo exit %ERRORLEVEL% > compile-rest.done
