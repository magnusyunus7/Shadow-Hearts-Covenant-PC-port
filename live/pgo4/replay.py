"""replay.py [at once, default 2] [capture:threads[:packets] ...]: draws saved captures with copies of the recording build. Each copy has its own file name, because
running programs of one name share their counters; they are not called ps2EntryRunner*, so train.py may run beside it. Counts: rq\\<capture>-<threads>\\."""
import sys,os,shutil,subprocess,time,queue,threading
from pathlib import Path
H=Path(__file__).resolve().parent; W=H.parent; G=W/'vulkan-prototype'/'game'; S=W/'claude-stab'; src=G/'ps2EntryRunner.vulkan-pgo4train.exe'
C={'field':G/'bench'/'field-cap_1.bin.pre','dmenu':G/'bench'/'dmenu-cap_1.bin.pre','title':G/'bench'/'title-cap_1.bin.pre'}
D=['field:8','field:2','b-0_1:8','bo3-1_1:8','cf-3_1:8','gw-13_1:8','g4-10_2:8','lb-28_1:8','b-0_1:2','cf-3_1:2','gw-13_1:2','dmenu:8','title:8:1500']
k=int(sys.argv[1]) if len(sys.argv)>1 else 2; Q=queue.Queue(); [Q.put(x) for x in (sys.argv[2:] or D)]
def work(i):
    x=H/'rp'; x.mkdir(exist_ok=True); exe=x/f'gstrain{i}.exe'
    if not exe.exists() or exe.stat().st_mtime!=src.stat().st_mtime: shutil.copy2(src,exe)
    while 1:
        try: a=Q.get_nowait()
        except queue.Empty: return
        c,t,p=(a.split(':')+['',''])[:3]; t=t or '8'; f=C.get(c,S/f'cap-{c}.bin'); d=H/'rq'/f'{c}-{t}'; d.mkdir(parents=True,exist_ok=True)
        for o in d.glob('*.pgc'): o.unlink()
        e={k_:v for k_,v in os.environ.items() if not k_.startswith('PS2X_')}; e.update(PATH=str(G)+';'+os.environ['PATH'],VCPROFILE_PATH=str(d),PS2X_GS_THREAD='1',PS2X_GS_WORKERS=t,PS2X_GS_QUEUE='512',PS2X_GS_SMALL_RUN_PIXELS='2048',PS2X_GS_VULKAN_BATCH='0',PS2X_GS_BAND_SHIFT='4',PS2X_TRAIN_REPLAY=str(f),PS2X_TRAIN_PACKETS=p)
        t0=time.time(); r=subprocess.run([str(exe)],cwd=G,env=e,stdout=open(d/'out.txt','w'),stderr=subprocess.STDOUT,timeout=1800)
        o=[l for l in (d/'out.txt').read_text(errors='replace').split('\n') if 'train-replay' in l]; print(time.strftime('%H:%M:%S'),a,'exit',r.returncode,o,[(q.name,q.stat().st_size) for q in d.glob('*.pgc')],'%.0f s'%(time.time()-t0),flush=True)
A=[threading.Thread(target=work,args=(i+1,)) for i in range(k)]; [a.start() for a in A]; [a.join() for a in A]
