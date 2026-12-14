# build_musicfix.py: compiles the patched IOP timer manager and links it into two exes:
#   ps2EntryRunner.vulkan-musicfix.exe  = printfix + timer fix   (run-musicfix-test.cmd)
#   ps2EntryRunner.vulkan-vu16m.exe     = vu16 + timer fix       (run-vu16m-test.cmd)
# Each launcher: its base launcher with the exe swapped; --music-old = PS2X_IOP_TIMER_ZR=0.
# Run from build_musicfix.cmd (Visual Studio x64 tools).
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path(r'C:\shc\port')
subprocess.run([sys.executable, '-I', str(here / 'patch_musicfix.py')], check=True)
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
obj = here / 'iop_timrman.obj'
subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / 'emulator' / 'imports' / 'iop_timrman.cpp')], check=True)
old_obj = '"' + str(work / 'claude-ioptrim' / 'iop_timrman.obj') + '"'

def link(base_rsp, base_name, name):
    rsp = base_rsp.read_text()
    assert rsp.count(old_obj) == 1
    rsp = rsp.replace(old_obj, '"' + str(obj) + '"')
    pgd_old = f'vu-gs-{base_name}.pgd'
    assert rsp.count(pgd_old) == 1
    shutil.copyfile(game / pgd_old, game / f'vu-gs-{name}.pgd')
    rsp = rsp.replace(pgd_old, f'vu-gs-{name}.pgd')
    assert rsp.count(f'ps2EntryRunner.vulkan-{base_name}.') >= 3
    rsp = rsp.replace(f'ps2EntryRunner.vulkan-{base_name}.', f'ps2EntryRunner.vulkan-{name}.')
    out = here / f'{name}-link.rsp'
    out.write_text(rsp, encoding='ascii')
    r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
    (here / f'link-{name}.log').write_text(r.stdout + r.stderr)
    for line in (r.stdout + r.stderr).splitlines():
        if ' error ' in line.lower():
            print(line)
    if r.returncode != 0:
        raise SystemExit(1)
    print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
    launcher(base_name, name)

def launcher(base_name, name):
    raw = (game / f'run-{base_name}-test.cmd').read_bytes().decode('ascii')
    nl = '\r\n' if '\r\n' in raw else '\n'
    lines = raw.split(nl)
    assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
    body = nl.join(lines[2:])
    old_exe = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base_name}.exe"'
    assert body.count(old_exe) == 1
    body = body.replace(old_exe, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"')
    body = body.replace('set "PS2X_AUDIO_TARGET_MS="', 'set "PS2X_AUDIO_TARGET_MS=180"')  # sound 180 ms behind, as the user chose
    head = ['@echo off', 'setlocal',
            f'rem Music speed fix (claude-musicfix): run-{base_name}-test.cmd, but the IOP timer counter restarts at',
            'rem   the compare match before its handler runs, as on the PS2. The sound driver\'s 1 ms timer ran',
            'rem   at the wrong rate and the music played too fast. --music-old = as before.',
            'set "PS2X_IOP_TIMER_ZR="',
            'for %%a in (%*) do if /i "%%~a"=="--music-old" set "PS2X_IOP_TIMER_ZR=0"',
            f'rem Everything below is run-{base_name}-test.cmd.']
    (game / f'run-{name}-test.cmd').write_bytes((nl.join(head) + nl + body).encode('ascii'))
    print('Wrote', game / f'run-{name}-test.cmd')

link(work / 'claude-printfix' / 'printfix-link.rsp', 'printfix', 'musicfix')
link(work / 'claude-vu16' / 'vu16-link.rsp', 'vu16', 'vu16m')
