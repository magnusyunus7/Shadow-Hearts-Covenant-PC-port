"""bgload.py <n>: n processes at normal priority, each busy about 80% of the time in pieces of 5 to 60 ms, until stdin closes"""
import sys,time,random,multiprocessing as M
def w(s):
    r=random.Random(s); x=0
    while 1:
        t=time.perf_counter()+r.uniform(.005,.06)
        while time.perf_counter()<t: x=(x*7+1)&0xffffff
        time.sleep(r.uniform(.001,.015))
if __name__=='__main__':
    p=[M.Process(target=w,args=(i,),daemon=True) for i in range(int(sys.argv[1]))]
    [q.start() for q in p]; sys.stdin.read(); [q.terminate() for q in p]
