from pathlib import Path
import re
import shutil
import subprocess

patch = Path(__file__).resolve().parent
game = patch.parent
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
scheduler = Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/EeScheduler.cpp')
compile_log = build / 'ps2_runtime.dir/Release/ps2_runtime.tlog/CL.command.1.tlog'
command, = (line for line in compile_log.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and line.upper().endswith('EESCHEDULER.CPP'))

source = scheduler.read_text()

def insert(marker, replacement):
    global source
    assert source.count(marker) == 1, marker
    source = source.replace(marker, replacement, 1)

insert('void EeScheduler::run()\n{\n    assertExecutor();',
       'void EeScheduler::run()\n{\n    assertExecutor();\n' + (patch / 'scheduler_capture.inc').read_text())
insert('    while (!m_stopRequested.load(std::memory_order_acquire))\n    {\n        processPendingEvents();',
       '''    while (!m_stopRequested.load(std::memory_order_acquire))
    {
        if (watchBattle && (++stallSampleCountdown % 256u) == 0u)
            captureStall();
        processPendingEvents();''')
insert('                waitForEvent();\n                continue;\n',
       '                if (watchBattle)\n                    captureStall();\n                waitForEvent();\n                continue;\n')
insert('            if (badPcDiag)\n            {\n                DispatchRecord &rec',
       '''            const bool battleDispatch = watchBattle && badPcEntered >= 0x220000u &&
                                        badPcEntered < 0x6e8480u && isBattle();
            if (badPcDiag || battleDispatch)
            {
                DispatchRecord &rec''')

cpp = patch / 'EeScheduler.cpp'
cpp.write_text('#include "battle_stall.h"\n' + source, encoding='utf-8')
obj = patch / 'EeScheduler.obj'
flags = command.rsplit(' ', 1)[0]
flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
assert count == 1
flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "scheduler.pdb"}"', flags)
assert count == 1
response = patch / 'compile.rsp'
response.write_text(f'{flags}\n"{cpp}"\n', encoding='ascii')
subprocess.run(['cl', f'@{response}'], check=True, cwd=game)

options = (game / 'game-assist-link.rsp').read_text()
shutil.copyfile(game / 'vu-gs-assist-test.pgd', game / 'vu-gs-stall-test.pgd')
options = options.replace('vu-gs-assist-test.pgd', 'vu-gs-stall-test.pgd')
options = options.replace('ps2EntryRunner.vulkan-assist-test.', 'ps2EntryRunner.vulkan-stall-test.')
options = f'"{obj}"\n' + options
response = patch / 'link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
