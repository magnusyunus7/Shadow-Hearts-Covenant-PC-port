# Builds ps2EntryRunner.vulkan-safety.exe: the printfix build with this folder's MemoryCard, VU,
# LibC and PS2_RUNTIME_FUSION objects (patch_safety.py), and writes run-safety-test.cmd on top of
# run-printfix-test.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
stubs = Path(r'C:\shc\port\ps2xRuntime\src\lib\Kernel\Stubs')
subprocess.run([sys.executable, '-I', str(here / 'patch_safety.py'), str(stubs)], check=True)
shutil.copyfile(work / 'claude-heaphint' / 'live_probe.h', here / 'live_probe.h')


def compile_one(base, pairs, cwd, name):
    rsp = base.read_text()
    for a, b in pairs:
        assert rsp.count(str(a)) == 1, a
        rsp = rsp.replace(str(a), str(b))
    out = here / f'{name}-compile.rsp'
    out.write_text(rsp)
    subprocess.run(['cl', f'@{out}'], check=True, cwd=cwd)


old_dir = work / 'claude-disctray'
for n in ('MemoryCard', 'VU', 'LibC'):
    compile_one(old_dir / 'CD-compile.rsp',
                ((old_dir / 'CD.obj', here / f'{n}.obj'), (old_dir / 'CD.cpp', here / f'{n}.cpp')), stubs, n)
heap = work / 'claude-heaphint'
compile_one(heap / 'runtime-compile.rsp',
            ((heap / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
             (heap / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp'),
             (heap / 'heaphint-runtime.pdb', here / 'safety-runtime.pdb')), game, 'runtime')
if '--compile-only' in sys.argv:
    raise SystemExit(0)

rsp = (work / 'claude-printfix' / 'printfix-link.rsp').read_text()
libc = f'"{work / "claude-printfix" / "LibC.obj"}"'
heapobj = f'"{heap / "PS2_RUNTIME_FUSION.obj"}"'
assert rsp.count(libc) == 1 and rsp.count(heapobj) == 1
sep = '\n' if '\n' in rsp else ' '
rsp = rsp.replace(libc, sep.join(f'"{here / n}.obj"' for n in ('LibC', 'MemoryCard', 'VU')))
rsp = rsp.replace(heapobj, f'"{here / "PS2_RUNTIME_FUSION.obj"}"')
assert rsp.count('vu-gs-printfix.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-printfix.') >= 3
shutil.copyfile(game / 'vu-gs-printfix.pgd', game / 'vu-gs-safety.pgd')
rsp = rsp.replace('vu-gs-printfix.pgd', 'vu-gs-safety.pgd')
rsp = rsp.replace('ps2EntryRunner.vulkan-printfix.', 'ps2EntryRunner.vulkan-safety.')
out = here / 'safety-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-safety.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-safety.exe')

base = (game / 'run-printfix-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-printfix.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Safer saves (claude-safety): run-printfix-test.cmd, but\n'
               'rem   - both memory cards are copied to card-backups at start when they changed,\n'
               'rem   - a save that was cut off no longer makes the game see no saves at all,\n'
               'rem   - Esc no longer closes the game, and closing the window waits for a save to finish,\n'
               'rem   - three math functions now give what the game\'s own code gives.\n'
               'rem   As before: set PS2X_CARD_BACKUP=0, PS2X_CARD_SAFE=0, PS2X_ESC_QUIT=1, PS2X_VU0_OLD=1\n'
               'rem   or PS2X_FABS_OLD=1 before starting.\n'
               'rem Everything below is run-printfix-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('printfix', 'safety'))
(game / 'run-safety-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-safety-test.cmd')
