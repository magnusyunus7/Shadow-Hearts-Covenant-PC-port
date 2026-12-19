"""fiodis.py <FIO irx> <from> <to>: disassemble the file module at its run address (base 0x45d00), with imports and jal targets named."""
import struct,sys
d=open(sys.argv[1],'rb').read(); a0,a1=int(sys.argv[2],16),int(sys.argv[3],16)
sh,=struct.unpack_from('<I',d,0x1c); ph,=struct.unpack_from('<I',d,0x1c); n=struct.unpack_from('<H',d,0x2c)[0]
B=int(sys.argv[4],16) if len(sys.argv)>4 else 0x45d00
for i in range(n):
    t,off,va,pa,fs,ms=struct.unpack_from('<6I',d,ph+32*i)
    if t==1: break
img=bytearray(d[off:off+fs])
so,=struct.unpack_from('<I',d,0x20); sn=struct.unpack_from('<H',d,0x30)[0]
hi=[]
W=lambda a:struct.unpack_from('<I',img,a)[0]
def put(a,v): struct.pack_into('<I',img,a,v&0xffffffff)
for i in range(sn):
    s=struct.unpack_from('<10I',d,so+40*i)
    if s[1]!=9: continue
    for k in range(s[5]//8):
        o,inf=struct.unpack_from('<2I',d,s[4]+8*k); ty=inf&255
        if o+4>len(img): continue
        v=W(o)
        if ty==2: put(o,v+B)
        elif ty==4: put(o,(v&0xfc000000)|((v&0x3ffffff)+(B>>2))&0x3ffffff)
        elif ty==5: hi.append(o)
        elif ty==6:
            lo=v&0xffff; lo=lo-65536 if lo&32768 else lo
            for h in hi:
                x=((W(h)&0xffff)<<16)+lo+B; put(h,(W(h)&0xffff0000)|((x+0x8000)>>16)&0xffff)
            hi=[]; put(o,(v&0xffff0000)|((lo+B)&0xffff))
imp={}
for a in range(0,len(img)-20,4):
    if W(a)==0x41e00000:
        name=img[a+12:a+20].rstrip(b'\0').decode('latin1'); p=a+20
        while W(p)==0x03e00008: imp[B+p]=f'{name}#{W(p+4)&0xffff}'; p+=8
R=['zero','at','v0','v1','a0','a1','a2','a3','t0','t1','t2','t3','t4','t5','t6','t7','s0','s1','s2','s3','s4','s5','s6','s7','t8','t9','k0','k1','gp','sp','fp','ra']
S={0:'sll',2:'srl',3:'sra',4:'sllv',8:'jr',9:'jalr',24:'mult',25:'multu',26:'div',27:'divu',16:'mfhi',18:'mflo',33:'addu',35:'subu',36:'and',37:'or',38:'xor',39:'nor',42:'slt',43:'sltu'}
I={9:'addiu',10:'slti',11:'sltiu',12:'andi',13:'ori',14:'xori'}; M={32:'lb',33:'lh',35:'lw',36:'lbu',37:'lhu',40:'sb',41:'sh',43:'sw'}
if a0==0:
    for k,v in sorted(imp.items()): print(hex(k),v)
    sys.exit()
hiv={}
for a in range(a0,a1,4):
    w=W(a-B); op=w>>26; s,t,r=w>>21&31,w>>16&31,w>>11&31; im=w&0xffff; si=im-65536 if im&32768 else im
    if w==0: x='nop'
    elif op==0:
        f=w&63; x=f'{S.get(f,f)} '+(f'{R[r]}, {R[t]}, {w>>6&31}' if f in(0,2,3) else R[s] if f==8 else f'{R[r]}, {R[s]}, {R[t]}')
    elif op in(2,3): g=(w&0x3ffffff)<<2; x=('j ' if op==2 else 'jal ')+f'{g:x} {imp.get(g,"")}'
    elif op in(4,5,6,7): x=['beq','bne','blez','bgtz'][op-4]+f' {R[s]}, {R[t]} -> {a+4+si*4:x}'
    elif op==1: x=('bgez' if t&1 else 'bltz')+f' {R[s]} -> {a+4+si*4:x}'
    elif op==15: x=f'lui {R[t]}, {im:x}'; hiv[t]=im<<16
    elif op in I: x=f'{I[op]} {R[t]}, {R[s]}, {si:#x}'+(f'   ={(hiv[s]+si):x}' if s in hiv else '')
    elif op in M: x=f'{M[op]} {R[t]}, {si:#x}({R[s]})'+(f'   [{(hiv[s]+si):x}]' if s in hiv else '')
    else: x=f'.{w:08x}'
    print(f'{a:x}  {x}')
