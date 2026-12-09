# Builds ps2EntryRunner.vulkan-iopvoice.exe: the iopret build with this folder's iop_emulator.obj
# (patch_voice.py on claude-iopret's patched IOP sources: eight of the sound driver's per-voice,
# per-slot and per-channel loops skip idle entries; PS2X_IOP_VOICE_SKIP=0 = iopret).
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-iopret' / 'src', src)
subprocess.run([sys.executable, '-I', str(here / 'patch_voice.py')], check=True)

# Same flags as claude-iopret (and claude-smoothaudio before it).
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)

rsp = (work / 'claude-iopret' / 'iopret-link.rsp').read_text()
old = '"' + str(work / 'claude-iopret' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(iop_obj) + '"')
assert rsp.count('vu-gs-iopret.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopret.pgd', game / 'vu-gs-iopvoice.pgd')
rsp = rsp.replace('vu-gs-iopret.pgd', 'vu-gs-iopvoice.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopret.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopret.', 'ps2EntryRunner.vulkan-iopvoice.')
out = here / 'iopvoice-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopvoice.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iopvoice.exe')

base = (game / 'run-iopret-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopret.exe"'
assert base.count(old_exe) == 1
lines = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopvoice.exe"').split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem Sound driver voice loops skip clear voices (claude-iopvoice): run-iopret-test.cmd, but eight loops',
          'rem   in SDRV_IOP.IRX that test one voice, slot or channel per pass (7 to 13 IOP instructions) move',
          'rem   straight to the next busy one. Registers end as the skipped passes leave them and every',
          'rem   skipped instruction is still counted, so IOP timing is unchanged.',
          'rem   --voice-old = run every pass, --voice-check = predict skips and compare them (slower).',
          'set "PS2X_IOP_VOICE_SKIP="',
          'for %%a in (%*) do if /i "%%~a"=="--voice-old" set "PS2X_IOP_VOICE_SKIP=0"',
          'for %%a in (%*) do if /i "%%~a"=="--voice-check" set "PS2X_IOP_VOICE_SKIP=2"',
          'rem Everything below is run-iopret-test.cmd.']
(game / 'run-iopvoice-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-iopvoice-test.cmd')
