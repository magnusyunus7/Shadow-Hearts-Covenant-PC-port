# Builds ps2EntryRunner.vulkan-vu1all.exe: the newprog build plus every other VU1 program in the game's executable
# (SLUS_210.41; disc 2's file is the same), translated ahead of time (vu1all_programs.cpp = addall.py). Writes
# run-vu1all-test.cmd (--no-vu1-all = PS2X_VU1_ALL=0).
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
includes = ['/I', str(work / 'claude-vu1reg'), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
obj = here / 'vu1all_programs.obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(obj), str(here / 'vu1all_programs.cpp')], check=True)
rsp = (work / 'claude-newprog' / 'newprog-link.rsp').read_text()
old = '"' + str(work / 'claude-newprog' / 'newprog_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-newprog.pgd') == 1
shutil.copyfile(game / 'vu-gs-newprog.pgd', game / 'vu-gs-vu1all.pgd')
rsp = rsp.replace('vu-gs-newprog.pgd', 'vu-gs-vu1all.pgd')
assert rsp.count('ps2EntryRunner.vulkan-newprog.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-newprog.', 'ps2EntryRunner.vulkan-vu1all.')
out = here / 'vu1all-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu1all.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-vu1all.exe')

base = (game / 'run-newprog-test.cmd').read_bytes().decode('ascii')
for a, b in (('set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-newprog.exe"', 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1all.exe"'),
             ('set "PS2X_VU1_AOT_DUMP="', 'set "PS2X_VU1_AOT_DUMP=%~dp0vu1-captures\\untranslated.bin"')):
    assert base.count(a) == 1, a
    base = base.replace(a, b)
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem All VU1 programs translated (claude-vu1all): run-newprog-test.cmd plus the VU1 programs in the game\'s',
          'rem   executable that had no translation yet (they ran in the slow interpreter until now). A program that',
          'rem   still has none is saved to vu1-captures\\untranslated.bin by itself (no F6 needed).',
          'rem   --no-vu1-all = those programs interpreted again.',
          'set "PS2X_VU1_ALL="',
          'for %%a in (%*) do if /i "%%~a"=="--no-vu1-all" set "PS2X_VU1_ALL=0"',
          'rem Everything below is run-newprog-test.cmd.']
(game / 'run-vu1all-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-vu1all-test.cmd')
