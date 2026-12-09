# Builds ps2EntryRunner.vulkan-vu1reg.exe: the steady build with leaner translated VU1 programs.
# claude-darkbat\programs.cpp (the game's 20 translated programs) goes through xform_flags.py (MAC and
# status flags only where something reads them), xform_plain.py (SIMD MAX/MINI/ITOF/FTOI/ABS) and
# xform_lower.py (FCEQ/FCAND/FCOR/DIV/MTIR/MFP inline);
# combine.py keeps the old translation next to the new one (PS2X_VU1_REG=0 = old). Writes
# run-vu1reg-test.cmd (--vu1-old = old programs).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
py = sys.executable
src = work / 'claude-darkbat' / 'programs.cpp'
subprocess.run([py, '-I', str(here / 'xform_flags.py'), str(src), str(here / 'g_fl.cpp')], check=True)
subprocess.run([py, '-I', str(here / 'xform_plain.py'), str(here / 'g_fl.cpp'), str(here / 'g_flp.cpp')], check=True)
subprocess.run([py, '-I', str(here / 'xform_lower.py'), str(here / 'g_flp.cpp'), str(here / 'g_new.cpp')], check=True)
subprocess.run([py, '-I', str(here / 'combine.py'), str(src), str(here / 'g_new.cpp'),
                str(here / 'vu1reg_programs.cpp')], check=True)

includes = ['/I', str(here), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
obj = here / 'vu1reg_programs.obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(obj), str(here / 'vu1reg_programs.cpp')], check=True)

rsp = (work / 'claude-steady' / 'steady-link.rsp').read_text()
old = '"' + str(work / 'claude-darkbat' / 'darkbat_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-steady.pgd') == 1
shutil.copyfile(game / 'vu-gs-steady.pgd', game / 'vu-gs-vu1reg.pgd')
rsp = rsp.replace('vu-gs-steady.pgd', 'vu-gs-vu1reg.pgd')
assert rsp.count('ps2EntryRunner.vulkan-steady.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-steady.', 'ps2EntryRunner.vulkan-vu1reg.')
out = here / 'vu1reg-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu1reg.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-vu1reg.exe')

base = (game / 'run-steady-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = '\r\n'.join(lines[2:])
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-steady.exe"'
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1reg.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Leaner VU1 programs (claude-vu1reg): run-steady-test.cmd, but the translated VU1 programs skip the',
    'rem   MAC and status flag work nothing reads, and run MAX/MINI/ITOF/FTOI/ABS on all four lanes at',
    'rem   once, with a few lower ops inline. Same results bit for bit (replays identical).',
    'rem   --vu1-old = the old translated programs.',
    'set "PS2X_VU1_REG="',
    'for %%a in (%*) do if /i "%%~a"=="--vu1-old" set "PS2X_VU1_REG=0"',
    'rem Everything below is run-steady-test.cmd.',
]
(game / 'run-vu1reg-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-vu1reg-test.cmd')
