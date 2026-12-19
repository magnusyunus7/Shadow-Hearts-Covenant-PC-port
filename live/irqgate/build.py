# build.py: ps2EntryRunner.vulkan-irqgate.exe = the presfast build with iop_emulator.obj from patch_irqgate.py. Run: run.cmd build.py
# run.cmd build.py worst = ps2EntryRunner.vulkan-irqworst.exe, the test program that aims disc callbacks at the worst moment.
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
subprocess.run([sys.executable, '-I', str(here / 'patch_irqgate.py')], check=True)
worst = sys.argv[1:] == ['worst']
aim = sys.argv[1:] == ['aim'] # ps2EntryRunner.vulkan-irqaim.exe: aims the upload interrupt at the sound driver's flag write
obj = here / ('iop_emulator_worst.obj' if worst else 'iop_emulator_aim.obj' if aim else 'iop_emulator.obj')
port, src = Path('C:/shc/port'), here / 'iopsrc'
subprocess.run(['cl', '/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}', '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS',
                '/DNDEBUG', '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR', '/std:c++20', '/bigobj', '/TP', f'/Fo{obj}', *(['/DPS2X_IRQ_WORST'] if worst else ['/DPS2X_DMA_WORST'] if aim else []),
                str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
base, name = 'presfast', 'irqworst' if worst else 'irqaim' if aim else 'irqgate'
rsp = (work / 'claude-presfast' / 'presfast-link.rsp').read_text()
anchor = str(work / 'claude-gamefast' / 'iop_emulator.obj')
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, str(obj))
assert rsp.count(f'vu-gs-{base}.pgd') == 1 and rsp.count(f'ps2EntryRunner.vulkan-{base}.') >= 3
shutil.copyfile(game / f'vu-gs-{base}.pgd', game / f'vu-gs-{name}.pgd')
rsp = rsp.replace(f'vu-gs-{base}.pgd', f'vu-gs-{name}.pgd').replace(f'ps2EntryRunner.vulkan-{base}.', f'ps2EntryRunner.vulkan-{name}.')
out = here / f'{name}-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / f'link-{name}.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print((r.stdout + r.stderr)[-3000:]); raise SystemExit(1)
print('Built', game / f'ps2EntryRunner.vulkan-{name}.exe')
src = (game / f'run-{base}-test.cmd').read_bytes().decode('ascii')
old = f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{base}.exe"'
assert src.count(old) == 1
(game / f'run-{name}-test.cmd').write_bytes(src.replace(old, f'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-{name}.exe"').encode('ascii'))
(game / f'run-{name}-disc2.cmd').write_bytes(('@echo off\r\nset "PS2X_START_DISC=2"\r\ncall "%~dp0run-' + name + '-test.cmd" %*\r\n').encode('ascii'))
print(f'Wrote run-{name}-test.cmd and run-{name}-disc2.cmd')
