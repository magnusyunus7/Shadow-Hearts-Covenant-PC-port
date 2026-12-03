from pathlib import Path
import re
import subprocess
target=Path('C:/shc/port/out/dbg/ps2xRuntime')
work=Path(__file__).parent
compile_log=target/'ps2EntryRunner.dir/Release/ps2EntryRunner.tlog/CL.command.1.tlog'
command,=(l for l in compile_log.read_text(encoding='utf-16').splitlines() if l.startswith('/c ') and '/Yc"' in l)
flags=command.strip().rsplit(' ',1)[0].replace('/Yc"','/Yu"')
# Force an absolute output path so the current directory can remain in the scratch workspace.
units=target/'CMakeFiles/ps2EntryRunner.dir/Unity'
options=(work/'field_stack_fixed.rsp').read_text()
for n in (613,644):
    name=f'unity_{n}_cxx'
    outfile=work/f'{name}.obj'
    custom,num=re.subn(r'/Fo"[^"]+"',lambda _:f'/Fo"{outfile}"',flags)
    assert num==1
    custom,num=re.subn(r'/Fd"[^"]+"',lambda _:f'/Fd"{work / "battle-entry.pdb"}"',custom)
    assert num==1
    response=work/'battle-entry-compile.rsp'
    response.write_text(custom+f'\n"{units / (name+".cxx")}"\n',encoding='ascii')
    subprocess.run(['cl',f'@{response}'],check=True)
    assert outfile.stat().st_size>0
    options,num=re.subn(r'"[^"\r\n]*\\field-test-objects\\'+name.upper()+r'\.OBJ"',lambda _:f'"{outfile}"',options)
    assert num==1
options=options.replace('field-stack-fixed.', 'battle-entry-fixed.')
response=work/'battle-entry-link.rsp'
response.write_text(options,encoding='ascii')
subprocess.run(['link',f'@{response}'],check=True)
