# Builds ps2EntryRunner.vulkan-playlog.exe: the vifimg build (the top speed build) with this folder's
# vu_core.obj (patch_playlog.py on claude-vu1reset's vu_core.cpp, same compile line), and writes
# run-playlog-test.cmd on top of run-vifimg-test.cmd. Run from build_playlog.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
vuaot = work / 'claude-vuaot'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
obj = here / 'game-obj'
obj.mkdir(exist_ok=True)

subprocess.run([sys.executable, '-I', str(here / 'patch_playlog.py')], check=True)
includes = ['/I', str(vuaot), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
common = ['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20']
subprocess.run(common + ['/GL'] + includes + ['/Fo' + str(obj) + '\\', str(here / 'vu_core.cpp')], check=True)

rsp = (work / 'claude-vifimg' / 'vifimg-link.rsp').read_text()
old = '"' + str(work / 'claude-vu1reset' / 'game-obj' / 'vu_core.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj / 'vu_core.obj') + '"')
assert rsp.count('vu-gs-vifimg.pgd') == 1
shutil.copyfile(game / 'vu-gs-vifimg.pgd', game / 'vu-gs-playlog.pgd')
rsp = rsp.replace('vu-gs-vifimg.pgd', 'vu-gs-playlog.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vifimg.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vifimg.', 'ps2EntryRunner.vulkan-playlog.')
out = here / 'playlog-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-playlog.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-playlog.exe')

base = (game / 'run-vifimg-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vifimg.exe"'
assert base.count(old_exe) == 1
base = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-playlog.exe"')
old_key = 'set "PS2X_VU1_KEY_SAMPLE="'
assert base.count(old_key) == 1
base = base.replace(old_key, 'set "PS2X_VU1_KEY_SAMPLE=%PLAYLOG_SAMPLE%"')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Play logging (claude-playlog): run-vifimg-test.cmd (same speed build) plus:',
          'rem   - the previous C:\\shc\\research\\run.log is kept as playlogs\\run-<date-time>.log before the new run',
          'rem     overwrites it;',
          'rem   - every 10 s the run log lists the VU1 programs that took the most time ("[vu1]   program ...");',
          'rem   - F6 in the game window records 96 VU1 runs of the scene on screen into',
          'rem     vu1-captures\\scene-<date-time>.bin ("[vu1:sample]" lines say when it starts and is done, a few',
          'rem     seconds); press F6 again for another scene. Only the recorded runs go slower.',
          'rem   --no-capture = no F6 recording; --no-prog-stats = no per-program lines.',
          'if not exist "%~dp0playlogs" mkdir "%~dp0playlogs"',
          'if not exist "%~dp0vu1-captures" mkdir "%~dp0vu1-captures"',
          'if exist "C:\\shc\\research\\run.log" for /f "usebackq delims=" %%t in (`powershell -NoProfile -Command "(Get-Item \'C:\\shc\\research\\run.log\').LastWriteTime.ToString(\'yyyyMMdd-HHmmss\')"`) do copy /y "C:\\shc\\research\\run.log" "%~dp0playlogs\\run-%%t.log" >nul',
          'set "PLAYLOG_SAMPLE=%~dp0vu1-captures\\scene"',
          'set "PS2X_VU1_PROG_STATS=1"',
          'for %%a in (%*) do if /i "%%~a"=="--no-capture" set "PLAYLOG_SAMPLE="',
          'for %%a in (%*) do if /i "%%~a"=="--no-prog-stats" set "PS2X_VU1_PROG_STATS="',
          'rem Everything below is run-vifimg-test.cmd (with PS2X_VU1_KEY_SAMPLE from PLAYLOG_SAMPLE).']
(game / 'run-playlog-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-playlog-test.cmd')
