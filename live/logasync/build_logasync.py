# Builds ps2EntryRunner.vulkan-logasync.exe: the iopaot build plus log_async.obj (log lines written to
# disk by their own thread; PS2X_LOG_ASYNC=0 = iopaot), and writes run-logasync-test.cmd on top of
# run-iopaot-test.cmd. Run from build_logasync.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
obj = here / 'log_async.obj'
subprocess.run(['cl', '/c', '/nologo', '/W3', '/O2', '/DNDEBUG', '/EHsc', '/MD', '/GS', '/std:c++20', '/TP',
                f'/Fo{obj}', str(here / 'log_async.cpp')], check=True)
rsp = (work / 'claude-iopaot' / 'iopaot-link.rsp').read_text()
first = '"' + str(work / 'claude-iopaot' / 'iop_emulator.obj') + '"'
assert rsp.count(first) == 1
rsp = rsp.replace(first, first + ' "' + str(obj) + '"')
assert rsp.count('vu-gs-iopaot.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopaot.pgd', game / 'vu-gs-logasync.pgd')
rsp = rsp.replace('vu-gs-iopaot.pgd', 'vu-gs-logasync.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopaot.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopaot.', 'ps2EntryRunner.vulkan-logasync.')
out = here / 'logasync-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-logasync.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-logasync.exe')
base = (game / 'run-iopaot-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopaot.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-logasync.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Log written in the background (claude-logasync): run-iopaot-test.cmd, but a slow disk write of the',
          'rem   run log no longer stops the game or the picture.',
          'rem   --log-sync = write it as before.',
          'set "PS2X_LOG_ASYNC="',
          'for %%a in (%*) do if /i "%%~a"=="--log-sync" set "PS2X_LOG_ASYNC=0"',
          'rem Everything below is run-iopaot-test.cmd.']
(game / 'run-logasync-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-logasync-test.cmd')
