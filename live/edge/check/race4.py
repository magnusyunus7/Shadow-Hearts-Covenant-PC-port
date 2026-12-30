"""race4.py <passes> <exe> <K=V,K=V;K=V..> <list.gif>...: how often 8 threads draw another picture than a single thread with all patches off"""
import subprocess,sys,os,re,time
os.chdir(os.path.dirname(os.path.abspath(__file__))); n,x=int(sys.argv[1]),sys.argv[2]
def go(w,m,p,f,**e):
    while os.path.exists('../claude-stab/QUIET'): time.sleep(5)
    o=subprocess.run([os.path.abspath(x),m,'../vulkan-prototype/batched/sprite.spv',str(p),'../claude-swring/r21.bin',f],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,env=dict(os.environ,PS2X_GS_BAND_SHIFT='4',PS2X_GS_WORKERS=str(w),**e)).stdout.decode(errors='replace')
    m=re.search(r'RACE(.*)',o); return {k:int(v) for k,v in (y.split(':') for y in m[1].split())} if m else {'FAIL':p}
for f in sys.argv[4:]:
    ref,=go(1,'cpu',1,f,PS2X_GS_ROW_SPRITE='0',PS2X_GS_SKIP_NOTHING='0',PS2X_GS_ALIGN='0'); s='%-28s'%os.path.basename(f)
    for v in sys.argv[3].split(';'):
        r=go(8,'amd',n,f,**dict(q.split('=') for q in v.split(',') if q)); s+=' | %s: '%v+('FAILED TO RUN' if 'FAIL' in r else '%d of %d other'%(sum(c for k,c in r.items() if k!=ref),sum(r.values())))
    print(s,flush=True)
