"""drive.py <pad file> <run log> <seconds>: loads the newest save in a game of any speed, by its own clock (tick= in the log), then random walking.
The game rereads the pad file when it changes."""
import re,sys,time,os,subprocess
pad,log,secs=sys.argv[1],sys.argv[2],float(sys.argv[3]); t0=time.time(); here=os.path.dirname(os.path.abspath(__file__))
def tick():
    try:
        with open(log,'rb') as f: f.seek(0,2); n=f.tell(); f.seek(max(0,n-60000)); d=f.read().replace(b'\0',b'')
    except OSError: return 0
    m=re.findall(rb'\[frame:rate\] tick=(\d+)',d); return int(m[-1]) if m else 0
def press(s): open(pad,'w').write(s+'\n'); print(time.strftime('%H:%M:%S'),tick(),s,flush=True)
def wait(v,least=2):
    a=tick(); b=time.time()
    while tick()<a+v and time.time()-t0<secs: time.sleep(.5)
    time.sleep(max(0,least-(time.time()-b)))
press('wait 1000')
while tick()>900 and time.time()-t0<60: time.sleep(.5)     # the log of the run before
while tick()<900 and time.time()-t0<secs: time.sleep(.5)
wait(int(os.environ.get('MOVIE','0')))   # the opening movie, before the first press
for s,v in [('start 900 0',110)]*8+[('cross 700 0',200),('cross 700 0',200),('up 500 0',90),('cross 700 0',330),('cross 700 0',500)]: press(s); wait(v)
subprocess.run([sys.executable,'-I',here+'/mkpad_slow.py',os.environ.get('SEED','71'),'4000',pad+'.tmp','roam'],check=True)
L=open(os.environ['WALKPAD']).read().split('\n') if os.environ.get('WALKPAD') else open(pad+'.tmp').read().split('\n')[8:]; open(pad,'w').write('\n'.join(L)); print(time.strftime('%H:%M:%S'),tick(),'walking',flush=True)
