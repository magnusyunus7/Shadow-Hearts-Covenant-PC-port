"""hop.py <tag> <exe> <launcher> <maps file> <burst threads> <tries> [extra]: jump between many areas in random order; stop and
leave the game open when it shows no new picture for 5 s. Writes a 32 MB copy of the game's memory then."""
import sys,time,subprocess,runpy,shutil,os
from pathlib import Path
tag,exe,launcher,mapsf,burst,tries=sys.argv[1:7]; extra=sys.argv[7] if len(sys.argv)>7 else 'PS2X_ERROR_BOX=0'
A=Path(__file__).resolve().parent
sys.argv=['sweep.py',tag,str(A/'he0'/'maps-run.txt'),exe,launcher,'10',extra+f';PS2X_SHC_BATTLE_STALL_CAPTURE={A}\\he0\\{tag}-stall.ram']
g=runpy.run_path(str(A/'sweep.py'),run_name='loop'); G=g['warp'].__globals__
say=g['say']; log=G['B']/'probe.log'
def pid(): return G['pid']
def quiet():
    try: return time.time()-os.stat(log).st_mtime
    except OSError: return 0
def stuck(what):
    say(f'FROZEN {what}: KEPT pid {pid()}')
    for i in (1,2,3):
        r=subprocess.run(['py','-3.11','-I',str(A/'threads.py'),str(pid())],capture_output=True,text=True); say(r.stdout+r.stderr); time.sleep(1)
    for i in (1,2):
        r=subprocess.run(['py','-3.11','-I',str(A/'he0'/'ramread.py'),str(pid()),'74ae30',str(A/'he0'/f'{tag}-{i}.ram')],capture_output=True,text=True); say(r.stdout+r.stderr); time.sleep(3)
    # make the scheduler's own stall capture fire: it looks for a battle (two values) with no DMA for a while
    g['probe']('poke32 45ea80 336f574d\npoke32 45ea84 2\n'); t=time.time()
    while time.time()-t<60 and b'[battle-stall] saved' not in (G['B']/'run.log').read_bytes(): time.sleep(1)
    shutil.copy(G['B']/'run.log',A/'he0'/f'{tag}.run.log'); shutil.copy(log,A/'he0'/f'{tag}.probe.log'); sys.exit(3)
DW=float(os.environ.get('DWELL','3')); n=boots=0; import random; bad={}
maps=[x.strip() for x in open(mapsf) if x.strip()]; order=[]
if int(burst): B=subprocess.Popen(['py','-3.11','-I',str(A/'burst.py'),burst],stdin=subprocess.PIPE)
last=None; t00=time.time()
while n<int(tries) and time.strftime('%H:%M')<os.environ.get('UNTIL','99'):
    if g['userplays'](): G['kill'](); say('USER IS PLAYING'); sys.exit(1)
    if pid() is None or not g['alive']():
        if pid() is not None: say('the game ended by itself?'); shutil.copy(G['B']/'run.log',A/'he0'/f'{tag}-ended-{boots}.run.log')
        g['boot'](); boots+=1
    if not order: order=[m for m in maps if bad.get(m,0)<1]; random.shuffle(order)
    t=time.time(); st=None
    while time.time()-t<8:
        if quiet()>5: stuck(f'after {last}, at {st}, try {n}')
        if not g['alive'](): break
        st=g['state']()
        if st and st[1] and quiet()<.6: break
        time.sleep(.1)
    else: bad[last]=bad.get(last,0)+1; say(f'no jump out of {last}: {st}'); G['kill'](); G['pid']=None; continue
    if not g['alive'](): continue
    last=order.pop(); g['warp'](st[0],last); n+=1
    t=time.time()
    while time.time()-t<DW:
        if quiet()>5: stuck(f'in {last}, try {n}')
        time.sleep(.1)
    if n%25==0: say(f'jumps {n} starts {boots} ({(time.time()-t00)/60:.0f} min)')
G['kill'](); say('no freeze')
