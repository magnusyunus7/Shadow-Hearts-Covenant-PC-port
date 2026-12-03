from pathlib import Path
import re,subprocess
work=Path(__file__).parent
target=Path('C:/shc/port/out/dbg/ps2xRuntime')
log=(target/'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog').read_text(encoding='utf16').splitlines()
pch,=(s for s in log if s.startswith('/c ') and '/Yc"' in s)
reg,=(s for s in log if s.startswith('/c ') and s.strip().endswith('REGISTER_FUNCTIONS.CPP'))
unity=target/'CMakeFiles/ps2EntryRunner.dir/Unity/unity_101_cxx.cxx'
registry=Path('C:/shc/port/ps2xRuntime/src/runner/register_functions.cpp')
options=(work/'battle-entry-link.rsp').read_text()
for name,cmd,src in (('unity_101_cxx',pch.replace('/Yc"','/Yu"'),unity),('register_functions',reg,registry)):
    flags=cmd.strip().rsplit(' ',1)[0]
    out=work/f'rng-{name}.obj'
    flags,n=re.subn(r'/Fo"[^"]+"',lambda _:f'/Fo"{out}"',flags)
    assert n==1
    flags,n=re.subn(r'/Fd"[^"]+"',lambda _:f'/Fd"{work / "battle-rng.pdb"}"',flags)
    assert n==1
    rsp=work/f'rng-{name}.rsp'
    rsp.write_text(flags+f'\n"{src}"\n',encoding='ascii')
    subprocess.run(['cl',f'@{rsp}'],check=True)
    assert out.stat().st_size>0
    options,n=re.subn(r'"[^"\r\n]*\\field-test-objects\\'+name.upper()+r'\.OBJ"',lambda _:f'"{out}"',options)
    assert n==1
rsp=work/'battle-rng-link.rsp'
rsp.write_text(options.replace('battle-entry-fixed.','battle-rng-fixed.'),encoding='ascii')
subprocess.run(['link',f'@{rsp}'],check=True)
