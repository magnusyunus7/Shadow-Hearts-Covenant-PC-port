from pathlib import Path
import re
import shutil
import subprocess

patch = Path(__file__).resolve().parent
game = patch.parent
build = Path('C:/shc/port/out/dbg/ps2xRuntime')
sources = Path('C:/shc/port/ps2xRuntime/src/runner')
unity = build / 'CMakeFiles/ps2EntryRunner.dir/Unity'
tlog = build / 'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command, = (line for line in tlog.read_text(encoding='utf-16').splitlines()
            if line.startswith('/c ') and '/Yc"' in line)
flags = command.strip().rsplit(' ', 1)[0].replace('/Yc"', '/Yu"')

emitter = 'sub_0031E940_0x31e940.cpp'
sizer = 'sub_00320730_0x320730.cpp'
src = (sources / emitter).read_text()
anchor = '    switch (ctx->pc) {'
assert src.count(anchor) == 1
src = src.replace(anchor, '''    const auto entrySize = [&](uint32_t index) {
        const uint32_t base = READ32(ADD32(GPR_U32(ctx, 19), 4));
        return READ16(base + index * shc_effect_packet::kEntryBytes +
                      shc_effect_packet::kPacketSizeOffset);
    };
    // A resumed function still has the effect pointer in the guest's saved s3.
    uint32_t activeCount = UINT32_MAX;
    const auto entryCount = [&] {
        if (activeCount == UINT32_MAX)
            activeCount = shc_effect_packet::activeEntryCount(
                READ32(ADD32(GPR_U32(ctx, 19), 8)), entrySize);
        return activeCount;
    };

''' + anchor, 1)
# The size pass already counts zero-size records as zero. Keep the transform
# indices, but skip those records during emission and mark the last active one.
pattern = r'(// 0x(?:31e998|31ecf8|31ed7c|31f1a8|31f928|31fcd0):[^\n]*\n    ctx->pc = [^\n]+\n    SET_GPR_S32\(ctx, [237], \(int32_t\))READ32\(ADD32\(GPR_U32\(ctx, 19\), 8\)\)'
src, count = re.subn(pattern, r'\g<1>entryCount()', src)
assert count == 6
anchor = 'label_31ed98:\n'
assert src.count(anchor) == 1
src = src.replace(anchor, anchor + '''    if (entrySize(GPR_U32(ctx, 18)) == 0) {
        goto label_31fcc8;
    }
''', 1)
(patch / emitter).write_text('#include "effect_packet.h"\n' + src, encoding='utf-8')

src = (sources / sizer).read_text()
for pc, old, new, comment in [
    ('3207a0', '16042', '16149', '    // Match the extra geometry window in the packet emitter.'),
    ('3207a4', '43691', '21846', ''),
]:
    pattern = rf'(// 0x{pc}:[^\n]*\n    ctx->pc = [^\n]*\n    SET_GPR_[^\n]*)\b{old}\b'
    src, count = re.subn(pattern, lambda m: (comment.lstrip() + '\n    ' if comment else '') + m[1] + new, src)
    assert count == 1, pc
(patch / sizer).write_text(src, encoding='utf-8')

unit = patch / 'unity_334_cxx.cxx'
src = (unity / unit.name).read_text()
for name in (emitter, sizer):
    original = f'#include "{(sources / name).as_posix()}"'
    assert src.count(original) == 1
    src = src.replace(original, f'#include "{name}"')
unit.write_text(src, encoding='utf-8')
obj = patch / 'unity_334_cxx.obj'
flags, count = re.subn(r'/Fo"[^"]+"', lambda _: f'/Fo"{obj}"', flags)
assert count == 1
flags, count = re.subn(r'/Fd"[^"]+"', lambda _: f'/Fd"{patch / "effect.pdb"}"', flags)
assert count == 1
response = patch / 'compile.rsp'
response.write_text(f'{flags}\n"{unit}"\n', encoding='ascii')
subprocess.run(['cl', f'@{response}'], check=True, cwd=game)

options = (game / 'battle-stall/link.rsp').read_text()
options, count = re.subn(r'"[^"\r\n]*\\field-test-objects\\UNITY_334_CXX\.OBJ"',
                         lambda _: f'"{obj}"', options)
assert count == 1
shutil.copyfile(game / 'vu-gs-stall-test.pgd', game / 'vu-gs-blessed-test.pgd')
options = options.replace('vu-gs-stall-test.pgd', 'vu-gs-blessed-test.pgd')
options = options.replace('ps2EntryRunner.vulkan-stall-test.', 'ps2EntryRunner.vulkan-blessed-test.')
response = patch / 'link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], check=True, cwd=game)
