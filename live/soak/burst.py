"""burst.py <threads> : short random bursts of processor load (0.05-0.4 s, every 0.3-1.5 s) until its parent ends."""
import os,sys,time,random,multiprocessing as mp
def w(seed,par):
    r=random.Random(seed); t0=time.time()
    while True:
        time.sleep(r.uniform(.3,1.5)); e=time.perf_counter()+r.uniform(.05,.4)
        while time.perf_counter()<e: pass
        if os.getppid()!=par: return
if __name__=='__main__':
    n=int(sys.argv[1]); s=int(time.time())
    P=[mp.Process(target=w,args=(s,os.getpid()),daemon=True) for _ in range(n)]
    [p.start() for p in P]
    try:
        while sys.stdin.read(1): pass   # ends when the parent closes the pipe
    finally: [p.terminate() for p in P]
