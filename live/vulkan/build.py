from pathlib import Path
import re
import shutil
import subprocess
import struct

here = Path(__file__).resolve().parent
root = here.parent
game = root/'game'
textured = root/'textured'

subprocess.run([root/'shader-tools/dxc.exe', '-spirv', '-fspv-target-env=vulkan1.1',
    '-T', 'cs_6_0', '-E', 'main', '-O3', here/'sprite.hlsl', '-Fo', here/'sprite.spv'], check=True)
words = [f'0x{word:08x}u' for word, in struct.iter_unpack('<I', (here/'sprite.spv').read_bytes())]
(here/'embedded_sprite.h').write_text('#pragma once\n#include <cstdint>\ninline constexpr uint32_t embeddedSprite[] = {\n' +
    '\n'.join('    ' + ', '.join(words[i:i+8]) + ',' for i in range(0, len(words), 8)) + '\n};\n')

flags = (textured/'GS_FRONTEND.rsp').read_text().strip()
response = here/'GS_FRONTEND.rsp'
response.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{response}'], check=True, cwd=here)
common = ['/nologo','/c','/O2','/MD','/EHsc','/std:c++20','/I../include','/I../game',
    '/IC:/shc/port/ps2xRuntime/include','/IC:/shc/port/ps2xRuntime/src/lib/Kernel',
    '/IC:/shc/port/ps2xIOP/include','/IC:/shc/port/out/dbg/_deps/raylib-src/src']
subprocess.run(['cl', *common, 'gpu_replay.cpp', 'capture_hybrid.cpp'], check=True, cwd=here)

target = game/'hybrid-batched.exe'
replay_flags = next(line.removeprefix('link ') for line in (textured/'build-textured.cmd').read_text().splitlines()
                    if line.startswith('link '))
replay_flags = replay_flags.replace('/OUT:hybrid.exe', f'/OUT:"{target}"')
for name in ('capture_hybrid.obj','GS_FRONTEND.obj','gpu_replay.obj'):
    replay_flags = replay_flags.replace(name,f'"{here/name}"')
for name in ('GS_CPU_BACKEND.obj','PS2_GS_MEMORY.obj','vk_loader.lib'):
    replay_flags = replay_flags.replace(name,f'"{textured/name}"')
for batch_name, directory in [('replay', textured), ('game', game)]:
    if batch_name == 'replay':
        shutil.copyfile(root/'profiled/vu-gs-weight8.pgd', here/'replay.pgd')
        options = replay_flags.replace('/PGD:vu-gs-weight8.pgd', f'/PGD:"{here/"replay.pgd"}"')
        build_vars = {
            'shcLib':r'C:\shc\port\out\dbg\ps2xRuntime\Release',
            'shcBuild':r'C:\shc\port\out\dbg',
            'shcAv':r'C:\shc\port\out\dbg\ThirdParty\ffmpeg-prefix\src\ffmpeg_external\bin',
        }
        for key, value in build_vars.items():
            options = options.replace(f'%{key}%', value)
    else:
        options = (game/'blessed-light-fix/link.rsp').read_text()
        for name in ('GS_FRONTEND.obj','gpu_replay.obj'):
            options, count = re.subn(r'"[^"\r\n]*\\game\\'+re.escape(name)+r'"', lambda _: f'"{here/name}"', options)
            assert count == 1
        shutil.copyfile(game/'vu-gs-blessed-test.pgd', game/'vu-gs-batched-test.pgd')
        options = options.replace('vu-gs-blessed-test.pgd','vu-gs-batched-test.pgd')
        options = options.replace('ps2EntryRunner.vulkan-blessed-test.', 'ps2EntryRunner.vulkan-batched-test.')
        options += f'\n/MAP:"{game/"ps2EntryRunner.vulkan-batched-test.map"}"\n'
    response = here/f'link-{batch_name}.rsp'
    response.write_text(options, encoding='ascii')
    subprocess.run(['link', f'@{response}'], check=True, cwd=directory)
