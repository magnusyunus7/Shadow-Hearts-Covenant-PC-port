from pathlib import Path
import re
import shutil
import subprocess

work=Path(__file__).resolve().parent
game=work.parent/'vulkan-prototype/game'
build=Path('C:/shc/port/out/dbg/ps2xRuntime')
original=Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/Stubs/GS.cpp')
tlog=build/'ps2_runtime.dir/Release/ps2_runtime.tlog/CL.command.1.tlog'
command,=(line for line in tlog.read_text(encoding='utf-16').splitlines()
           if line.startswith('/c ') and line.upper().endswith('STUBS\\GS.CPP'))
base=original.read_text()
base=base.replace('#include <atomic>', '#include <atomic>\n#include <cstring>\n#include <vector>')
anchor='#include "runtime/ee_scheduler.h"'
assert base.count(anchor)==1
base=base.replace(anchor, anchor+'\n#include "runtime/gs/ps2_gs_memory.h"\n#include "field_snapshot.inc"')
old='        uint32_t sbp = (static_cast<uint32_t>(img.vram_addr) * 2048u) / 256u;'
assert base.count(old)==1
base=base.replace(old,'''        // sceGsSetDefStoreImage receives the source base in GS blocks.
        const uint32_t sbp = img.vram_addr;''')
old='        runtime->gs().consumeLocalToHostBytes(dst, totalImageBytes);'
assert base.count(old)==1
base=base.replace(old, '''        const uint32_t copied = runtime->gs().consumeLocalToHostBytes(dst, totalImageBytes);
        if (getRegU32(ctx, 31) == shc_shatter::storeReturnPc &&
            sbp == shc_shatter::scratchBlock && img.psm == 2 && img.x == 0 && img.y == 0 &&
            img.width == shc_shatter::width && img.height == shc_shatter::height)
        {
            const bool recovered = shc_shatter::recoverBlankReadback(dst, copied);
            if (std::getenv("PS2X_SHC_SHATTER_TRACE"))
                std::fprintf(stderr, "[shatter:readback] bytes=%u/%u field_recovery=%u\\n",
                             copied, totalImageBytes, static_cast<unsigned>(recovered));
        }''')
source=work/'GS.cpp'
source.write_text(base)
obj=work/'GS_SHATTER.obj'
flags=command.rsplit(' ',1)[0]
flags,count=re.subn(r'/Fo"[^"]+"',lambda _: f'/Fo"{obj}"',flags)
assert count==1
flags,count=re.subn(r'/Fd"[^"]+"',lambda _: f'/Fd"{work/"shatter.pdb"}"',flags)
assert count==1
response=work/'compile.rsp'
response.write_text(f'{flags} /I"{original.parent}"\n"{source}"\n',encoding='ascii')
subprocess.run(['cl',f'@{response}'],check=True,cwd=work)

runner=original.parents[3]/'runner'
copy_source=runner/'sub_003E9730_0x3e9730.cpp'
code=copy_source.read_text()
anchor='label_3e97fc:\n'
assert code.count(anchor)==1
code=code.replace(anchor, anchor+'''    // Preserve the field framebuffer selected by the encounter transition.
    if (READ32(ADD32(GPR_U32(ctx, 29), 128u)) == 0x3e5b6cu)
        shc_shatter::captureField(runtime, GPR_U32(ctx, 21));
''')
declaration='namespace shc_shatter { void captureField(PS2Runtime *, uint32_t); }\n\n'
code=code.replace('// Function:', declaration+'// Function:', 1)
(work/copy_source.name).write_text(code, encoding='utf-8')

unit=work/'unity_527_cxx.cxx'
unity=build/'CMakeFiles/ps2EntryRunner.dir/Unity'/unit.name
code=unity.read_text()
include=f'#include "{copy_source.as_posix()}"'
assert code.count(include)==1
unit.write_text(code.replace(include, f'#include "{copy_source.name}"'), encoding='utf-8')
unity_obj=work/'unity_527_cxx.obj'
tlog=build/'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command,=(line for line in tlog.read_text(encoding='utf-16').splitlines()
          if line.startswith('/c ') and '/Yc"' in line)
flags=command.strip().rsplit(' ',1)[0].replace('/Yc"', '/Yu"')
flags,count=re.subn(r'/Fo"[^"]+"',lambda _: f'/Fo"{unity_obj}"',flags)
assert count==1
flags,count=re.subn(r'/Fd"[^"]+"',lambda _: f'/Fd"{work/"shatter-unity.pdb"}"',flags)
assert count==1
response=work/'compile-unity.rsp'
response.write_text(f'{flags}\n"{unit}"\n',encoding='ascii')
subprocess.run(['cl',f'@{response}'],check=True,cwd=game)

options=(work.parent/'vulkan-prototype/batched/with-map.rsp').read_text()
options,count=re.subn(r'"[^"\r\n]*\\field-test-objects\\UNITY_527_CXX\.OBJ"',
                      lambda _: f'"{unity_obj}"',options)
assert count==1
shutil.copyfile(game/'vu-gs-batched-test.pgd',game/'vu-gs-shatter-test.pgd')
options=options.replace('vu-gs-batched-test.pgd','vu-gs-shatter-test.pgd')
options=options.replace('ps2EntryRunner.vulkan-batched-test.','ps2EntryRunner.vulkan-shatter-test.')
response=work/'link.rsp'
response.write_text(f'"{obj}"\n'+options,encoding='ascii')
subprocess.run(['link',f'@{response}'],check=True,cwd=game)
