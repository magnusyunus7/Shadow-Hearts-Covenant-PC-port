# Builds ps2EntryRunner.vulkan-ioptrim.exe: the titlesimd build with this folder's IOP objects
# (patch_ioptrim.py on claude-tickbudget's sources: less work per interpreted IOP instruction;
# PS2X_IOP_TRIM=0 = old path), and writes run-ioptrim-test.cmd next to it. Run from build_ioptrim.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path(r'C:\shc\port')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_ioptrim.py')], check=True)
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
objs = {}
for src in ['emulator/core/iop_memory.cpp', 'emulator/iop_emulator.cpp', 'emulator/imports/iop_timrman.cpp',
            'emulator/imports/iop_intrman.cpp', 'emulator/core/iop_cpu.cpp']:
    obj = here / (Path(src).stem + '.obj')
    subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / src)], check=True)
    objs[obj.name] = obj

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
for old_dir, name in [('claude-tickbudget', 'iop_timrman.obj'), ('claude-sndtimer', 'iop_intrman.obj'),
                      ('claude-sndtimer', 'iop_memory.obj'), ('claude-sndtimer', 'iop_emulator.obj')]:
    old = '"' + str(work / old_dir / name) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(objs[name]) + '"')
anchor = '/FORCE:MULTIPLE '
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + '"' + str(objs['iop_cpu.obj']) + '" ', 1)
assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-ioptrim.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-ioptrim.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-ioptrim.')
out = here / 'ioptrim-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-ioptrim.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-ioptrim.exe')

base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-ioptrim.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Lighter IOP interpreter loop (claude-ioptrim): the titlesimd build (run-titlesimd-test.cmd),',
    'rem   but the sound CPU interpreter skips per-instruction checks that had nothing to do (import',
    'rem   stub lookup, DMA hand-over, callback queue) and fetches instructions directly. Same results.',
    'rem   PS2X_IOP_TRIM=0 (or --no-trim) = old loop.',
    'set "PS2X_IOP_TRIM="',
    'if /i "%~1"=="--no-trim" set "PS2X_IOP_TRIM=0"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-ioptrim-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-ioptrim-test.cmd')
