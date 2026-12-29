"""train.py A|B [seconds at most]: plays with the recording build (one boot, then many areas) and takes the counts with pgosweep at every step.
A: opening movie, menus, save 12 of disc 1, then jumps through areas and walks in each. B: save 28, the lava bridge back and forth (T4HH triangles, battles), then
some more areas. Starts through bench.ps1 (muted, as ps2EntryRunner.quiet.exe: pgosweep needs that name). Counts: pgc\\<run>-<nn>-<step>.pgc.
PS2X_GS_WORKERS=2 (GW): with 8 the counting makes it slower. All waits go by the game's own clock (tick=), it runs at 4-6 instead of 60."""
import sys,os,time,re,runpy,subprocess,shutil
from pathlib import Path
run=sys.argv[1]; most=float(sys.argv[2]) if len(sys.argv)>2 else 2700; H=Path(__file__).resolve().parent; W=H.parent; S=W/'claude-stab'; G_=W/'vulkan-prototype'/'game'; T0=time.time()
AREAS={'A':['MS_09_U','SM_30_U','PA_06_U','FU_17_U','GI_01_N','RO_15_U','SK_04_U','HE_14_N'],'B':['HE_14_N','MS_09_U','GI_01_N']}[run]
tag='pgo4'+run; lava='\n'.join(['down 90000 500']+['up 45000 300','repeat 3 cross 900 1500','down 45000 300','repeat 3 cross 900 1500']*40)+'\n'
walk='\n'.join(['repeat 2 triangle 900 4000','down 900 1500','cross 900 3000','repeat 4 circle 900 1500']); (H/'pads'/'lava.pad').write_text(lava)
os.environ['SWEEP_PAD']=str(H/'pads'/'wait.pad'); (H/'pads'/'wait.pad').write_text('wait 1000000\n')
if run=='B': os.environ['SWEEP_SAVE']=str(G_/'test-card'/'mc1'/'BASLUS-21041-SH2'/'SH2-013')
sys.argv=['sweep.py',tag,str(H/'pads'/'none.txt'),'ps2EntryRunner.vulkan-pgo4train.exe','run-pgo4train-test.cmd','18',f'PS2X_ERROR_BOX=0;PS2X_PANEL=0;PS2X_THREAD_PRIORITY=0;PS2X_GS_WORKERS={os.environ.get("GW","2")}']
(H/'pads'/'none.txt').write_text(''); g=runpy.run_path(str(S/'sweep.py'),run_name='lib'); G=g['boot'].__globals__; G['WATCH']=G['WATCH'].replace('every 20 ','every 2 '); assert 'every 2 ' in G['WATCH']
V=r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64'; n=0; L=G_/'bench'/'run.log'
def say(*a): print(time.strftime('%H:%M:%S'),*a,flush=True)
def tick():
    try:
        with open(L,'rb') as f: f.seek(0,2); e=f.tell(); f.seek(max(0,e-60000)); d=f.read().replace(b'\0',b'')
    except OSError: return 0
    m=re.findall(rb'\[frame:rate\] tick=(\d+)',d); return int(m[-1]) if m else 0
def sweep(step):
    global n; n+=1; f=H/'pgc'/f'{run}-{n:02d}-{step}.pgc'
    r=subprocess.run([V+r'\pgosweep.exe','ps2EntryRunner.quiet.exe',str(f)],capture_output=True,text=True); say('counts',f.name,f.stat().st_size if f.exists() else 'NONE '+(r.stdout+r.stderr)[-200:],'tick',tick())
def stop():
    if time.time()-T0>most: say('time is up'); return True
    if g['userplays'](): say('USER IS PLAYING, stopping'); return True
    if G['pid'] is None or not g['alive'](): say('the game is gone'); return True
    return False
def wait(ticks):
    a=tick()
    while tick()<a+ticks:
        if stop(): return False
        time.sleep(1)
    return True
def ready(ticks):
    a=tick()
    while tick()<a+ticks:
        if stop(): return None
        st=g['state']()
        if st and st[1]: return st
        time.sleep(1)
    return None
assert not g['userplays'](),'a game is running'
pad=S/f'sweep-{tag}.pad.txt'; e=dict(os.environ,MOVIE='400' if run=='A' else '0')
if run=='B': e['WALKPAD']=str(H/'pads'/'lava.pad')
d=None
try:
    # drive.py loads the save by the game's clock; it starts writing the pad file once boot() has put it there
    d=subprocess.Popen([sys.executable,'-c',f'import time,runpy,sys;time.sleep(14);sys.argv=["drive.py",{str(pad)!r},{str(L)!r},"1500"];runpy.run_path({str(H/"drive.py")!r},run_name="__main__")'],env=e,stdout=open(H/'log'/f'drive-{run}.out','w'),stderr=subprocess.STDOUT,cwd=H)
    g['boot'](); say('started, pid',G['pid'])
    while d.poll() is None:
        if stop(): raise SystemExit(1)
        time.sleep(2)
    say('loaded, tick',tick()); sweep('boot')
    ok=wait(1500 if run=='B' else 250); sweep('lava' if run=='B' else 'first')
    for m in AREAS if ok else []:
        st=ready(1500 if run=='B' else 500)  # B: maybe still in a battle
        if not st: say(m,'cannot jump:',g['state']()); break
        g['warp'](st[0],m); say('jump to',m)
        a=tick(); st=None
        while tick()<a+260 and not (st and st[2]==m):
            if stop(): break
            time.sleep(1); st=g['state']()
        say(m,'reached' if st and st[2]==m else 'NOT reached',st)
        if m==AREAS[-2]: pad.write_text(walk+'\n'+pad.read_text()) # the menu once
        if not wait(320): break
        sweep(m); g['shot'](m)
finally:
    if d and d.poll() is None: d.kill()
    g['kill'](); say('done after %.0f min'%((time.time()-T0)/60),n,'files')
