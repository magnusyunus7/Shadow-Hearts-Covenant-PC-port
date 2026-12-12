# Builds ps2EntryRunner.vulkan-gsown.exe: the vu1mt build with this folder's GS_FRONTEND.obj and
# GS_CPU_BACKEND.obj (patch_own.py; compile them first with build_bench.cmd), and writes
# run-gsown-test.cmd on top of run-vu1mt-test.cmd. "uncap" = also a benchmark build without real-time pacing.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'


def link(src_rsp, src, dst):
    rsp = src_rsp.read_text()
    for n in ('GS_FRONTEND.obj', 'GS_CPU_BACKEND.obj'):
        old = f'"{work / "claude-gsupload" / n}"'
        assert rsp.count(old) == 1, old
        rsp = rsp.replace(old, f'"{here / n}"')
    assert rsp.count(f'vu-gs-{src}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{src}.') >= 3
    shutil.copyfile(game / f'vu-gs-{src}.pgd', game / f'vu-gs-{dst}.pgd')
    rsp = rsp.replace(f'vu-gs-{src}.pgd', f'vu-gs-{dst}.pgd')
    rsp = rsp.replace(f'ps2EntryRunner.vulkan-{src}.', f'ps2EntryRunner.vulkan-{dst}.')
    out = here / f'{dst}-link.rsp'
    out.write_text(rsp, encoding='ascii')
    r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
    (here / f'link-{dst}.log').write_text(r.stdout + r.stderr)
    if r.returncode != 0:
        print(r.stdout[-3000:], r.stderr[-3000:])
        raise SystemExit(r.returncode)
    print('Built', game / f'ps2EntryRunner.vulkan-{dst}.exe')


link(work / 'claude-vu1mt' / 'vu1mt-link.rsp', 'vu1mt', 'gsown')
if 'uncap' in sys.argv[1:]:
    link(work / 'claude-vu1mt' / 'uncap-link.rsp', 'vu1mt-uncap', 'gsown-uncap')

base = (game / 'run-vu1mt-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-vu1mt.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Drawing from its own target in the helper ring (claude-gsown): run-vu1mt-test.cmd, but a draw\n'
               'rem   that reads the picture it draws into (blur, glow) no longer stops the GS thread.\n'
               'rem   --own-wait = it stops, as before.\n'
               'set "PS2X_GS_OWN_RING="\n'
               'for %%a in (%*) do if /i "%%~a"=="--own-wait" set "PS2X_GS_OWN_RING=0"\n'
               'rem Everything below is run-vu1mt-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('vu1mt', 'gsown'))
(game / 'run-gsown-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-gsown-test.cmd')
