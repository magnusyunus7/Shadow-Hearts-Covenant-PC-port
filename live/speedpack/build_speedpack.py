# Builds ps2EntryRunner.vulkan-speedpack.exe: the titlesimd build with six exact speed-ups, each from
# its own folder (build those first) and each with its own off switch:
#   claude-vsyncsnap  GS_FRONTEND.obj          three VBlank snapshot buffers      PS2X_GS_SNAP_SLOTS=0
#   claude-t4upload   GS_CPU_BACKEND.obj       8-pixel T4HL/T4HH/T8H uploads      PS2X_GS_UPLOAD_SIMD=0
#   claude-dmapool    PS2_MEMORY.obj           reused VU1/GIF worker DMA buffers  PS2X_DMA_POOL=0
#   claude-ioptrim    iop_*.obj                lighter IOP interpreter loop       PS2X_IOP_TRIM=0
#   claude-vifbulk    ps2_vif1_interpreter.obj whole VIF1 UNPACK commands         PS2X_VIF_BULK=0
#   claude-kickbulk   game-obj\vu_core.obj     XGKICK catch-up in qword runs      PS2X_VU1_KICK_BULK=0
# and writes run-speedpack-test.cmd next to it (--all-off sets all six off switches).
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()


def swap(old, new):
    global rsp
    old_q, new_q = f'"{old}"', f'"{new}"'
    assert rsp.count(old_q) == 1, old
    assert new.exists(), new
    rsp = rsp.replace(old_q, new_q)


swap(work / 'claude-gsasync2' / 'GS_FRONTEND.obj', work / 'claude-vsyncsnap' / 'GS_FRONTEND.obj')
swap(work / 'claude-titlesimd' / 'GS_CPU_BACKEND.obj', work / 'claude-t4upload' / 'GS_CPU_BACKEND.obj')
swap(work / 'claude-eetimer2' / 'PS2_MEMORY.obj', work / 'claude-dmapool' / 'PS2_MEMORY.obj')
swap(work / 'claude-tickbudget' / 'iop_timrman.obj', work / 'claude-ioptrim' / 'iop_timrman.obj')
for name in ('iop_intrman.obj', 'iop_memory.obj', 'iop_emulator.obj'):
    swap(work / 'claude-sndtimer' / name, work / 'claude-ioptrim' / name)
swap(work / 'claude-vifunpack' / 'ps2_vif1_interpreter.obj', work / 'claude-vifbulk' / 'ps2_vif1_interpreter.obj')
swap(work / 'claude-vuaot' / 'game-obj' / 'vu_core.obj', work / 'claude-kickbulk' / 'game-obj' / 'vu_core.obj')
iop_cpu = work / 'claude-ioptrim' / 'iop_cpu.obj'
assert iop_cpu.exists()
anchor = '/FORCE:MULTIPLE '
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + f'"{iop_cpu}" ', 1)

assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-speedpack.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-speedpack.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-speedpack.')
out = here / 'speedpack-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-speedpack.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-speedpack.exe')

base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-speedpack.exe"')
switches = ['PS2X_GS_SNAP_SLOTS', 'PS2X_GS_UPLOAD_SIMD', 'PS2X_DMA_POOL', 'PS2X_IOP_TRIM', 'PS2X_VIF_BULK',
            'PS2X_VU1_KICK_BULK']
header = [
    '@echo off',
    'setlocal',
    'rem Speed pack (claude-speedpack): the titlesimd build (run-titlesimd-test.cmd) plus six exact',
    'rem   speed-ups, each with its own off switch (set to 0):',
    'rem   PS2X_GS_SNAP_SLOTS   VBlank snapshot in three buffers (GS thread never waits for the window)',
    'rem   PS2X_GS_UPLOAD_SIMD  4/8-bit texture uploads 8 pixels at a time',
    'rem   PS2X_DMA_POOL        DMA buffers for the VU1/GIF worker reused',
    'rem   PS2X_IOP_TRIM        lighter IOP (sound CPU) interpreter loop',
    'rem   PS2X_VIF_BULK        VIF1 UNPACK commands in one pass (PS2X_VIF_BULK_CHECK=1 compares)',
    'rem   PS2X_VU1_KICK_BULK   XGKICK transfers catch up in runs of qwords',
    'rem   --all-off turns all six off (= run-titlesimd-test.cmd).',
] + [f'set "{s}="' for s in switches] + [
    'set "PS2X_VIF_BULK_CHECK="',
    'if /i "%~1"=="--all-off" (',
] + [f'  set "{s}=0"' for s in switches] + [
    ')',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-speedpack-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-speedpack-test.cmd')
