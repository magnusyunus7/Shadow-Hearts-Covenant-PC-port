@echo off
rem make_input.cmd: from the game's executable to vu1all_programs.cpp (then build_vu1all.cmd).
cd /d "%~dp0"
if not exist img mkdir img
set "E=C:\shc\extracted\disc1\SLUS_210.41"
set "G=%~dp0..\claude-vu1v2\aot_gen.exe"
set "X=%~dp0..\claude-vu1reg"
py -3.11 -I mpgscan.py "%E%" > mpg.txt || exit /b 1
py -3.11 -I groups.py mpg.txt "%E%" ..\claude-newprog\programs.cpp img || exit /b 1
py -3.11 -I mkaot.py img all.bin || exit /b 1
py -3.11 -I filter.py all.bin ..\claude-newprog\programs.cpp new.bin "%G%" || exit /b 1
"%G%" new_only.cpp new.bin || exit /b 1
py -3.11 -I "%X%\xform_flags.py" new_only.cpp n_fl.cpp || exit /b 1
py -3.11 -I "%X%\xform_plain.py" n_fl.cpp n_flp.cpp || exit /b 1
py -3.11 -I "%X%\xform_lower.py" n_flp.cpp n_new.cpp || exit /b 1
py -3.11 -I addall.py ..\claude-newprog\newprog_programs.cpp n_new.cpp vu1all_programs.cpp
