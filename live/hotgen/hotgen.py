# hotgen.py <list file> <out prefix> [units]: rewrites hot recompiled game functions so the compiler can optimise them.
#
# The recompiler's code keeps every guest register in memory (ctx), sets ctx->pc at every instruction and lets most
# instructions be jumped to from outside. Here the low 64 bits of the GPRs, the FPRs and FCR31 live in local variables;
# they are written back before anything that can see ctx (guest calls, returns, other runtime calls) and read again
# after it. Same operations in the same order, same helper functions for the arithmetic. Entries other than the start,
# the return points of calls and the points where a checkpoint can resume go to the old function.
# A function with any statement not known here is refused.
import re,sys,os,glob,io
SRC='C:/shc/port/ps2xRuntime/src/runner'
MAXSIZE=600000 # characters of generated code; a few giant functions are half of the code and 5% of the time
class Refuse(Exception): pass
def put(path,text): # leaves an unchanged file alone, so that it is not compiled again
    if not os.path.exists(path) or open(path).read()!=text: open(path,'w').write(text)

# ---------- parse ----------
H=r'0x[0-9a-fA-F]+u?'
def val(s): return int(s.rstrip('u'),16)
class P:
    def __init__(s,lines): s.l=lines; s.i=0
    def peek(s): return s.l[s.i] if s.i<len(s.l) else None
    def next(s): s.i+=1; return s.l[s.i-1]
    def expect(s,t):
        x=s.next()
        if x!=t: raise Refuse('expected %r got %r'%(t,x[:90]))
def parse(p,end):
    # nodes: ('label',a) ('pc',v) ('pcdyn',) ('ds',bool) ('bpc',v) ('st',text) ('if',cond,body) ('goto',a) ('ret',) ('call',expr) ('switch',[(v,a)]) ('alt',addr,body)
    out=[]
    while True:
        x=p.next()
        if x==end: return out
        if x is None: raise Refuse('end')
        if not x or x.startswith('// '): continue
        m=re.fullmatch(r'label_([0-9a-f]+):',x)
        if m: out.append(('label',int(m[1],16))); continue
        m=re.fullmatch(r'label_(fallthrough_0x[0-9a-f]+):',x)
        if m: out.append(('label',m[1])); continue
        m=re.fullmatch(r'ctx->pc = (%s);'%H,x)
        if m: out.append(('pc',val(m[1]))); continue
        if x=='ctx->pc = jumpTarget;': out.append(('pcdyn',)); continue
        if x=='ctx->in_delay_slot = true;': out.append(('ds',True)); continue
        if x=='ctx->in_delay_slot = false;': out.append(('ds',False)); continue
        m=re.fullmatch(r'ctx->branch_pc = (%s);'%H,x)
        if m: out.append(('bpc',val(m[1]))); continue
        m=re.fullmatch(r'if \(ctx->pc == (%s)\) \{'%H,x)
        if m: out.append(('alt',val(m[1]),parse(p,'}'))); continue
        if x=='{': out+=parse(p,'}'); continue
        m=re.fullmatch(r'const bool (branch_taken_0x[0-9a-f]+) = (.*);',x)
        if m: out.append(('decl',m[1],m[2])); continue
        m=re.fullmatch(r'const uint32_t jumpTarget = (.*);',x)
        if m: out.append(('decl','jumpTarget',m[1])); continue
        m=re.fullmatch(r'if \((branch_taken_0x[0-9a-f]+)\) \{',x)
        if m: out.append(('if',m[1],parse(p,'}'))); continue
        if x=='if (runtime->eeCheckpointDue()) {': out.append(('if','CHECKPOINT',parse(p,'}'))); continue
        m=re.fullmatch(r'if \(!(runtime->dispatchGuestBranch\(rdram, ctx, .*\))\) \{',x)
        if m:
            p.expect('return;'); p.expect('}'); out.append(('call',m[1])); continue
        m=re.fullmatch(r'goto label_([0-9a-f]+);',x)
        if m: out.append(('goto',int(m[1],16))); continue
        m=re.fullmatch(r'goto label_(fallthrough_0x[0-9a-f]+);',x)
        if m: out.append(('goto',m[1])); continue
        if x=='return;': out.append(('ret',)); continue
        m=re.fullmatch(r'(sub_[0-9A-F]{8}_0x[0-9a-f]+)\(rdram, ctx, runtime\); return;',x)
        if m: out.append(('tail',m[1])); continue
        if x=='switch (jumpTarget) {':
            cs=[]
            while True:
                y=p.next()
                if y=='default: break;': p.expect('}'); break
                m=re.fullmatch(r'case (%s): goto label_([0-9a-f]+);'%H,y)
                if not m or val(m[1])!=int(m[2],16): raise Refuse('switch '+y[:80])
                cs.append(val(m[1]))
            out.append(('switch',cs)); continue
        if x.startswith('#if defined(PS2X_STRICT_RETURN_DIAGNOSTICS)'):
            while p.next()!='#else': pass
            continue
        if x=='#endif': continue
        if x[0]=='#' or x.endswith('{') or x=='}' or 'return' in x or 'goto' in x: raise Refuse('form '+x[:100])
        out.append(('st',x))

# ---------- statements ----------
GR=re.compile(r'(?<!SET_)GPR_(U32|S32|U64|S64|VEC)\(ctx, (\d+)\)')
SETRE=re.compile(r'SET_GPR_(U32|ZE32|S32|U64|S64|VEC)\(ctx, (\d+), ')
OKCTX=re.compile(r'ctx->(vu0_vf\[\d+\]|vu0_acc|vu0_q|vu0_p|vu0_i|vu0_r|vu0_status|vu0_mac_flags|vu0_clip_flags|vi\[\d+\]|lo1?|hi1?|sa|f_acc)(?!\w)')
MEM=re.compile(r'(?<![A-Z_a-z0-9])(READ|WRITE)(8|16|32|64|128)\(')
TRACE=re.compile(r'ps2TraceGuestWrite\(rdram, [^;]*, ctx\); ')
def close(t,i): # index of the bracket closing the one at i
    d=0
    while True:
        if t[i]=='(': d+=1
        elif t[i]==')':
            d-=1
            if d==0: return i
        i+=1
class St:
    # t: text with {G:kind:n} marks etc. resolved at emission; reads/writes as register names
    def __init__(s,t,ds):
        s.ds=ds; s.sync=False; s.raw=t
        u=TRACE.sub('',t)
        u=u.replace('FPU_SET_ACC(ctx, ','FPU_SET_ACC(CTX, ')
        cond=bool(re.match(r'if \(',u))
        # float <-> bits copies
        u=re.sub(r'std::memcpy\(&ctx->f\[(\d+)\], &(bits|tmp), sizeof\(\2\)\);',r'FSET\1 = std::bit_cast<float>(\2);',u)
        u=re.sub(r'std::memcpy\(&(bits|tmp), &ctx->f\[(\d+)\], sizeof\(\1\)\);',r'\1 = std::bit_cast<decltype(\1)>(F\2);',u)
        u=re.sub(r'\{ float f = ctx->f\[(\d+)\]; uint32_t bits; std::memcpy\(&bits, &f, sizeof\(bits\)\); ',r'{ const uint32_t bits = std::bit_cast<uint32_t>(F\1); ',u)
        u=re.sub(r'float f; std::memcpy\(&f, &bits, sizeof\(f\)\); ctx->f\[(\d+)\] = f;',r'FSET\1 = std::bit_cast<float>(bits);',u)
        u=re.sub(r'ctx->f\[(\d+)\] = (?!=)',r'FSET\1 = ',u)
        u=re.sub(r'ctx->f\[(\d+)\]',r'F\1',u)
        u=re.sub(r'ctx->fcr31 (\|?=) ',r'FCSET \1 ',u); fcread='ctx->fcr31' in u or 'FCSET |=' in u
        u=u.replace('ctx->fcr31','FC')
        s.r=set(); s.w=set(); s.vr=set(); s.vw=set(); s.may=cond or 'if (' in u
        for k,n in GR.findall(u):
            if n!='0': (s.vr if k=='VEC' else s.r).add('G'+n)
        for k,n in SETRE.findall(u):
            if n!='0': (s.vw if k=='VEC' else s.w).add('G'+n)
        for n in re.findall(r'(?<!\w)F(\d+)(?!\w)',u): s.r.add('F'+n)
        for n in re.findall(r'(?<!\w)FSET(\d+)(?!\w)',u): s.w.add('F'+n)
        if fcread: s.r.add('FC')
        if 'FCSET' in u: s.w.add('FC')
        # sets nested or repeated, or SET of register 0 whose value is not evaluated
        sets=SETRE.findall(u)
        left=GR.sub('',SETRE.sub('',u)); left=OKCTX.sub('',left)
        if re.search(r'(?<!\w)ctx(?!\w)',left) or 'runtime' in left:
            s.sync=True; s.r=set(); s.w=set(); s.vr=set(); s.vw=set(); s.may=False
        elif len(sets)>1: raise Refuse('two sets '+t[:80])
        if 'std::memcpy' in u and not s.sync: raise Refuse('memcpy '+t[:120])
        s.u=u
    def emit(s,pc,dirty,live):
        u=s.u
        if pc is None and MEM.search(u): raise Refuse('memory access with unknown pc')
        for m in reversed(list(MEM.finditer(u))):
            i=m.end()-1; pa='0x%Xu'%(pc|(1 if s.ds else 0))
            u=u[:m.start()]+'H'+m[1]+m[2]+'('+pa+', '+u[i+1:]
        def rd(m):
            k,n=m[1],m[2]
            if n=='0': return {'U32':'0U','S32':'0','U64':'0ULL','S64':'0LL','VEC':'_mm_setzero_si128()'}[k]
            if k=='VEC': return 'HVEC(%s)'%n if 'G'+n in dirty else 'ctx->r[%s]'%n
            return {'U32':'(uint32_t)G%s','S32':'(int32_t)G%s','U64':'G%s','S64':'(int64_t)G%s'}[k]%n
        m=SETRE.search(u)
        if m:
            e=close(u,u.index('(',m.start())); v=u[m.end():e]; k,n=m[1],m[2]; rest=u[e+1:]
            if not rest.startswith(';'): raise Refuse('set tail '+rest[:40])
            if n=='0': new=';'
            elif k=='VEC': new='{ const __m128i hv = %s; ctx->r[%s] = hv; %s}'%(v,n,'G%s = (uint64_t)_mm_cvtsi128_si64(hv); '%n if 'G'+n in live or s.may else '')
            else: new='G%s = %s(%s);'%(n,{'U32':'(uint64_t)(int64_t)(int32_t)','S32':'(uint64_t)(int64_t)(int32_t)','ZE32':'(uint64_t)(uint32_t)','U64':'(uint64_t)(int64_t)','S64':'(uint64_t)(int64_t)'}[k],v)
            u=u[:m.start()]+new+rest[1:]
        u=GR.sub(rd,u); u=re.sub(r'FSET(\d+)',r'F\1',u).replace('FCSET','FC').replace('FPU_SET_ACC(CTX','FPU_SET_ACC(ctx')
        return u
def reads(expr):
    r=set('G'+n for k,n in GR.findall(expr) if n!='0')
    if 'ctx->fcr31' in expr: r.add('FC')
    return r
def expr(e):
    e=e.replace('ctx->fcr31','FC')
    e=GR.sub(lambda m:{'U32':'0U','S32':'0','U64':'0ULL','S64':'0LL'}[m[1]] if m[2]=='0' else {'U32':'(uint32_t)G%s','S32':'(int32_t)G%s','U64':'G%s','S64':'(int64_t)G%s'}[m[1]]%m[2],e)
    if 'ctx' in e or 'READ' in e: raise Refuse('expr '+e[:100])
    return e

# ---------- flatten ----------
class N:
    __slots__=('k','a','b','pc','ds','succ','D','L','Lin')
    def __init__(s,k,a=None,b=None,pc=None,ds=False): s.k=k; s.a=a; s.b=b; s.pc=pc; s.ds=ds; s.D=set(); s.L=set(); s.Lin=set()
def flatten(ast):
    out=[]; alts={}; cnt=[0]; decls={}
    def go(nodes,pc,ds):
        for n in nodes:
            k=n[0]
            if k=='label': out.append(N('label',n[1])); pc='join'
            elif k=='pc': pc=n[1]
            elif k=='pcdyn': pc='dyn'
            elif k=='ds': ds=n[1]
            elif k=='bpc': pass
            elif k=='st':
                if n[1] in (';',): continue
                out.append(N('st',St(n[1],ds),None,pc,ds))
            elif k=='decl':
                if n[1] in decls and n[1]!='jumpTarget': raise Refuse('declared twice')
                decls[n[1]]='uint32_t' if n[1]=='jumpTarget' else 'bool'
                out.append(N('decl',n[1],n[2]))
            elif k=='if':
                cnt[0]+=1; l='S%d'%cnt[0]
                out.append(N('unless',n[1],l)); q,d=go(n[2],pc,ds); out.append(N('label',l))
                if q!='dead' and q!=pc: pc='join'
                if q!='dead' and d!=ds: raise Refuse('delay state')
            elif k=='goto': out.append(N('goto',n[1],None,pc,ds)); pc='dead'
            elif k=='tail': out.append(N('ret',None,n[1],pc,ds)); pc='dead'
            elif k=='ret': out.append(N('ret',None,None,pc,ds)); pc='dead'
            elif k=='call': out.append(N('call',n[1],None,pc,ds)); 
            elif k=='switch':
                out.append(N('switch',n[1]))
            elif k=='alt': alts[n[1]]=n[2]
        return pc,ds
    pc,ds=go(ast,'join',False); out.append(N('ret',None,None,pc,ds))
    # a branch into a delay slot runs its instruction alone
    labels={n.a for n in out if n.k=='label'}; targets=set()
    for n in out:
        if n.k=='goto': targets.add(n.a)
        elif n.k=='switch': targets|=set(n.a)
    for a in sorted(targets,key=str):
        if a in alts:
            for i,n in enumerate(out):
                if n.k=='goto' and n.a==a: n.a='D%x'%a
                if n.k=='switch': n.a=[('D%x'%a if x==a else x) for x in n.a]
            out.append(N('label','D%x'%a)); go(alts[a],a,False)
        elif a not in labels: raise Refuse('no label %s'%a)
    return out,alts,decls

def analyse(ns,entries):
    lab={n.a:i for i,n in enumerate(ns) if n.k=='label'}
    for i,n in enumerate(ns):
        s=[]
        if n.k=='goto': s=[lab[n.a]]
        elif n.k=='ret': s=[]
        elif n.k=='switch': s=[lab[x] for x in n.a]+[i+1]
        elif n.k=='unless': s=[i+1,lab[n.b]]
        else: s=[i+1]
        n.succ=[x for x in s if x<len(ns)]
        if len(n.succ)!=len(s): raise Refuse('runs off the end')
    pred=[[] for _ in ns]
    for i,n in enumerate(ns):
        for j in n.succ: pred[j].append(i)
    # reachable
    seen=set(); work=[0]+[lab[e] for e in entries]
    while work:
        i=work.pop()
        if i in seen: continue
        seen.add(i); work+=ns[i].succ
    # D: registers that may have been changed since ctx was last written (before the node)
    def dout(n):
        d=n.D
        if n.k=='call' or (n.k=='st' and n.a.sync): return set()
        if n.k=='st': return (d|n.a.w)-(set() if n.a.may else n.a.vw)
        return d
    work=list(seen)
    while work:
        i=work.pop(); d=dout(ns[i])
        for j in ns[i].succ:
            if not d<=ns[j].D: ns[j].D=ns[j].D|d; work.append(j)
    def use(n):
        if n.k in('call','ret') or (n.k=='st' and n.a.sync): return set(n.D)
        if n.k=='st':
            u=set(n.a.r)|{x for x in n.a.vr if x in n.D}
            if n.a.may: u|=n.a.w|{x for x in n.a.vw if x in n.D}
            return u
        if n.k=='decl': return reads(n.b)
        return set()
    def lin(n,L):
        if n.k=='call' or (n.k=='st' and n.a.sync): return use(n)
        if n.k=='ret': return use(n)
        k=set() if n.k!='st' or n.a.may else n.a.w|n.a.vw
        return (L-k)|use(n)
    work=list(seen)
    while work:
        i=work.pop(); n=ns[i]; L=set()
        for j in n.succ: L|=ns[j].Lin
        x=lin(n,L); n.L=L
        if x!=n.Lin:
            n.Lin=x; work+=[q for q in pred[i] if q in seen]
    return lab,seen
def key(r): return (r[0],int(r[1:]) if r[1:].isdigit() else 0)
def flush(D): return ' '.join('ctx->f[%s] = %s;'%(r[1:],r) if r[0]=='F' and r!='FC' else 'ctx->fcr31 = FC;' if r=='FC' else 'HLOW(%s);'%r[1:] for r in sorted(D,key=key))
def load(L): return ' '.join('%s = ctx->f[%s];'%(r,r[1:]) if r[0]=='F' and r!='FC' else 'FC = ctx->fcr31;' if r=='FC' else 'G%s = HGET(%s);'%(r[1:],r[1:]) for r in sorted(L,key=key))

def convert(path):
    t=open(path,encoding='utf-8').read().replace('\r','')
    m=re.search(r'\n// Address: (0x[0-9a-f]+) - (0x[0-9a-f]+)\n',t)
    if not m: raise Refuse('no address line')
    start,end=int(m[1],16),int(m[2],16)
    m=re.search(r'\nvoid (sub_\w+)\(uint8_t\* rdram, R5900Context\* ctx, PS2Runtime \*runtime\) \{\n(.*?)\n\}\n',t,re.S); name,body=m[1],m[2]
    if t.count('PS2Runtime *runtime) {')!=1: raise Refuse('several functions')
    ns=re.search(r'\nnamespace (\w+) \{',t); ns=ns[1] if ns else None
    lines=[re.sub(r'\s+$','',x).strip() for x in body.split('\n')]
    # head: log entry, pc switch
    i=0; cases=set()
    while not re.fullmatch(r'ctx->pc = %su;'%hex(start),lines[i]):
        x=lines[i]; i+=1
        m=re.fullmatch(r'case (%s): goto label_([0-9a-f]+);'%H,x)
        if m:
            assert val(m[1])==int(m[2],16); cases.add(val(m[1])); continue
        if x in('','switch (ctx->pc) {','default: break;','}','#ifdef PS2_FUNCTION_LOG_TRACKER','#endif') or x.startswith('PS_LOG_ENTRY('): continue
        raise Refuse('head '+x[:80])
    ast=parse(P(lines[i:]+['<END>']),'<END>')
    nodes,alts,decls=flatten(ast)
    # entries: return points of calls, resume points of checkpoints
    lab={n.a for n in nodes if n.k=='label'}; E=set()
    for n in nodes:
        if n.k=='call':
            a=[x.strip() for x in n.a[n.a.index('(')+1:].split(',')]
            f=val(a[4])
            if f and f in cases and f in lab and f not in alts: E.add(f)
    for i,n in enumerate(nodes):
        if n.k=='unless' and n.a=='CHECKPOINT':
            q=nodes[i+1]
            if q.k!='ret' or not isinstance(q.pc,int): raise Refuse('checkpoint form')
            if q.pc in cases and q.pc in lab and q.pc not in alts: E.add(q.pc)
    E.discard(start)
    lm,seen=analyse(nodes,E)
    regs=set()
    for i in seen:
        n=nodes[i]; regs|=n.Lin|n.L|n.D
        if n.k=='st': regs|=n.a.w
    o=[]; w=o.append
    hn='hot_%s%08X'%((ns.replace('shc_ovl_','')+'_') if ns else '',start)
    w('// 0x%x - 0x%x'%(start,end)); w('static void %s(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)\n{'%hn)
    g=sorted((r for r in regs if r[0]=='G'),key=key); f=sorted((r for r in regs if r[0]=='F' and r!='FC'),key=key)
    if g: w('    uint64_t '+', '.join(g)+';')
    if f: w('    float '+', '.join(f)+';')
    if 'FC' in regs: w('    uint32_t FC;')
    for d,ty in decls.items(): w('    %s %s;'%(ty,d))
    inner=[a for a in range(start+4,end,4)]
    w('    if (const uint32_t at = ctx->pc; at != 0x%xu && at - 0x%xu < 0x%xu)\n    {'%(start,start,end-start))
    w('        switch (at)\n        {')
    for e in sorted(E): w('            case 0x%xu: HCOV(0); %s goto L%x;'%(e,load(nodes[lm[e]].Lin),e))
    w('            default: HOLD_%s(rdram, ctx, runtime); return;\n        }\n    }'%hn)
    if nodes[0].Lin: w('    '+load(nodes[0].Lin))
    used=set()
    for i in seen:
        n=nodes[i]
        if n.k=='goto': used.add(n.a)
        elif n.k=='switch': used|=set(n.a)
        elif n.k=='unless': used.add(n.b)
    used|=E
    ln=lambda a: a if isinstance(a,str) else 'L%x'%a; tails={n.b for n in nodes if n.k=='ret' and n.b}
    def pcset(n): 
        if n.pc=='dyn': return 'ctx->pc = jumpTarget;'
        if isinstance(n.pc,int): return 'ctx->pc = 0x%xu;'%n.pc
        raise Refuse('unknown pc at '+n.k)
    blk=0; newblk=True
    for i,n in enumerate(nodes):
        if i not in seen: continue
        if n.k=='label':
            if n.a in used: w('%s:;'%ln(n.a)); newblk=True
            continue
        if newblk: blk+=1; w('    HCOV(%d);'%blk); newblk=False
        if n.k=='st':
            if n.a.sync:
                w('    %s%s'%(flush(n.D)+' ' if n.D else '',pcset(n))+(' ctx->in_delay_slot = true; ctx->branch_pc = 0x%xu;'%(n.pc-4) if n.ds else ''))
                w('    '+n.a.raw)
                if n.ds: w('    ctx->in_delay_slot = false;')
                if n.L: w('    '+load(n.L))
            else:
                if n.a.w and not n.a.may and not (n.a.w & n.L) and not n.a.vw and not MEM.search(n.a.u) and len(n.a.w)==1 and not OKCTX.search(n.a.u) and 'FPU_' not in n.a.u: continue # value never used and never written back
                w('    '+n.a.emit(n.pc if isinstance(n.pc,int) else None,n.D,n.L))
        elif n.k=='decl': w('    %s = %s;'%(n.a,expr(n.b)))
        elif n.k=='unless':
            w('    if (!%s) goto %s;'%('HCHECKPOINT()' if n.a=='CHECKPOINT' else n.a,n.b)); newblk=True
        elif n.k=='goto': w('    goto %s;'%ln(n.a)); newblk=True
        elif n.k=='ret': w('    %s%s%s return;'%(flush(n.D)+' ' if n.D else '',pcset(n),' %s(rdram, ctx, runtime);'%n.b if n.b else '')); newblk=True
        elif n.k=='call':
            w('    %s%s'%(flush(n.D)+' ' if n.D else '',pcset(n))); w('    if (!%s) return;'%n.a)
            if n.L: w('    '+load(n.L))
        elif n.k=='switch':
            w('    switch (jumpTarget)\n    {'); [w('        case 0x%xu: goto %s;'%(int(str(a).lstrip('D'),16) if isinstance(a,str) else a,ln(a))) for a in n.a]; w('        default: break;\n    }')
    w('}'); return dict(hot=hn,name=name,ns=ns,start=start,end=end,entries=sorted(E),code='\n'.join(o),blocks=blk,path=path,tails=tails)

def find(sym): # map symbol -> source
    m=re.match(r'\?(sub_[0-9A-F]{8}_0x\w+)@(?:(\w+)@)?@',sym)
    return SRC+'/'+(m[2].replace('shc_ovl_','zz_ovl_')+'_' if m[2] else '')+m[1]+'.cpp'
def main():
    units=int(sys.argv[3]) if len(sys.argv)>3 else 8; ok=[]; bad=[]
    for l in open(sys.argv[1]):
        a=l.split()
        if not a: continue
        sym=a[1] if len(a)>1 else a[0]; p=find(sym)
        if not os.path.exists(p): bad.append((sym[:50],'no source')); continue
        try:
            f=convert(p)
            if len(f['code'])>MAXSIZE: bad.append((sym[:40],'too large: %d'%len(f['code']))); continue
            ok.append(f)
        except Refuse as e: bad.append((sym[:40],str(e)))
    pre=sys.argv[2]; per=[[] for _ in range(units)]; size=[0]*units
    for f in sorted(ok,key=lambda f:-len(f['code'])):
        k=size.index(min(size)); per[k].append(f); size[k]+=len(f['code'])
    for k,fs in enumerate(per):
        o=io.StringIO()
        if 1:
            o.write('// generated by hotgen.py\n#include "hot.h"\n')
            for f in fs:
                d='void %s(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);'%f['name']
                for x in sorted(f['tails']):
                    if f['ns']: raise SystemExit('tail in overlay')
                    o.write('void %s(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);\n'%x)
                o.write('%s\n#define HOLD_%s %s%s\n%s\n'%('namespace %s { %s }'%(f['ns'],d) if f['ns'] else d,f['hot'],f['ns']+'::' if f['ns'] else '',f['name'],f['code']))
                o.write('static constexpr uint32_t k_%s[] = {%s};\n'%(f['hot'],', '.join('0x%xu'%a for a in [f['start']]+f['entries'])))
            o.write('static const HotFunction k_list[] = {\n'+''.join('    {"%s", "%s", 0x%xu, 0x%xu, &%s%s, &%s, k_%s, %du, %du},\n'%(f['hot'],(f['ns'] or '').replace('shc_ovl_',''),f['start'],f['end'],f['ns']+'::' if f['ns'] else '',f['name'],f['hot'],f['hot'],len(f['entries'])+1,f['blocks']) for f in fs)+'};\n')
            o.write('extern const HotUnit g_hotUnit%d{k_list, %du};\n'%(k,len(fs)))
        put('%s%d.cpp'%(pre,k),o.getvalue())
    print('converted',len(ok),'refused',len(bad)); [print('  ',*b) for b in bad]
if __name__=='__main__': main()
