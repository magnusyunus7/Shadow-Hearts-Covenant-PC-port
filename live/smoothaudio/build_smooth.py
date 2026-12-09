# Builds ps2EntryRunner.vulkan-smooth.exe: the darkbat build with this folder's iop_emulator.obj and iop_memory.obj
# (claude-iopscan's IOP emulator with the steadier music tempo of patch_smooth.py), and writes
# run-smooth-test.cmd on top of run-darkbat-test.cmd. Run from build_smooth.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

# Same flags as claude-iopscan.
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(here / 'src' / 'emulator' / 'iop_emulator.cpp')], check=True)
# iop_memory.cpp includes iop_spu2.h (and so AudioStretch) too; the linked one was claude-ioptrim's,
# whose inline copy the linker kept. Built here from the same tree (iop_memory.cpp is identical to
# ioptrim's; the headers only add methods) so both objects carry the new tempo control.
mem_obj = here / 'iop_memory.obj'
subprocess.run(['cl', *flags, f'/Fo{mem_obj}', str(here / 'src' / 'emulator' / 'core' / 'iop_memory.cpp')], check=True)

options = (work / 'claude-darkbat' / 'darkbat-link.rsp').read_text()
old_obj = f'"{work / "claude-iopscan" / "iop_emulator.obj"}"'
assert options.count(old_obj) == 1, old_obj
options = options.replace(old_obj, f'"{iop_obj}"')
old_mem = f'"{work / "claude-ioptrim" / "iop_memory.obj"}"'
assert options.count(old_mem) == 1, old_mem
options = options.replace(old_mem, f'"{mem_obj}"')
assert options.count('vu-gs-darkbat.pgd') == 1
shutil.copyfile(game / 'vu-gs-darkbat.pgd', game / 'vu-gs-smooth.pgd')
options = options.replace('vu-gs-darkbat.pgd', 'vu-gs-smooth.pgd')
assert options.count('ps2EntryRunner.vulkan-darkbat.') >= 3
options = options.replace('ps2EntryRunner.vulkan-darkbat.', 'ps2EntryRunner.vulkan-smooth.')
out = here / 'smooth-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-smooth.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-smooth.exe')

base = (game / 'run-darkbat-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = '\r\n'.join(lines[2:])
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-darkbat.exe"'
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-smooth.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Steadier music in slow scenes (claude-smoothaudio): run-darkbat-test.cmd, but when the game runs',
    'rem   slower than real time the music tempo eases (at most 0.5 per second) instead of following every',
    'rem   swing, and comes back to normal gradually. --audio-old = old tempo control.',
    'set "PS2X_AUDIO_SMOOTH="',
    'set "PS2X_AUDIO_SMOOTH_SEC="',
    'set "PS2X_AUDIO_SMOOTH_SLEW="',
    'for %%a in (%*) do if /i "%%~a"=="--audio-old" set "PS2X_AUDIO_SMOOTH=0"',
    'rem Everything below is run-darkbat-test.cmd.',
]
(game / 'run-smooth-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-smooth-test.cmd')
