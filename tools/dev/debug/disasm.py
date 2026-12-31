"""Shows the PS2 code at an address, from the program files of your disc or from a copy of the memory; finds who uses an address.

  py tools/dev/debug/disasm.py 290f70 291040                       the main program
  py tools/dev/debug/disasm.py 4fc710 +40 --in FIELD               40 instructions of an overlay (OPENING, FIELD, BATTLE)
  py tools/dev/debug/disasm.py 290f70 +40 --ram out/test/a.ram     from a copy made by look.py --ram or by F9
  py tools/dev/debug/disasm.py --uses 43fc68                       which instructions read, write, call or point at it, in all four files

Covers the main processor and its vector unit commands; what it does not know is printed as a number. For reading only: the output is
the game's code and must not go into the repository. The names sub_XXXXXXXX of the translated code are the addresses used here."""
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

PROGRAMS = {'main': c.build.BOOT[1][0], 'OPENING': 'OPENING.BIN', 'FIELD': 'FIELD.BIN', 'BATTLE': 'BATTLE.BIN'}
DATA = [b'', 0]  # the bytes and the address of the first one


def program(name):
    """(address, bytes) of a program file as it lies in memory."""
    sys.path.insert(0, str(c.ROOT / 'tools/recomp'))
    import prepare_elf
    f = c.OUT / 'disc' / PROGRAMS[name]
    if not f.is_file():
        raise c.Stop(f'{f} is missing: py build.py --only disc')
    return prepare_elf.memory(name, f.read_bytes())


R=['zero','at','v0','v1','a0','a1','a2','a3','t0','t1','t2','t3','t4','t5','t6','t7','s0','s1','s2','s3','s4','s5','s6','s7','t8','t9','k0','k1','gp','sp','fp','ra']
def w(a): return struct.unpack_from('<I',DATA[0],a-DATA[1])[0]
def s16(x): return x-0x10000 if x&0x8000 else x
SP={0:'sll',2:'srl',3:'sra',4:'sllv',8:'jr',9:'jalr',10:'movz',11:'movn',12:'syscall',16:'mfhi',18:'mflo',24:'mult',26:'div',32:'add',33:'addu',34:'sub',35:'subu',36:'and',37:'or',38:'xor',39:'nor',42:'slt',43:'sltu',44:'dadd',45:'daddu',47:'dsubu',20:'dsllv',22:'dsrlv',23:'dsrav',56:'dsll',58:'dsrl',59:'dsra',60:'dsll32',62:'dsrl32',63:'dsra32'}
I={8:'addi',9:'addiu',10:'slti',11:'sltiu',12:'andi',13:'ori',14:'xori',15:'lui',24:'daddi',25:'daddiu'}
M={32:'lb',33:'lh',35:'lw',36:'lbu',37:'lhu',39:'lwu',40:'sb',41:'sh',43:'sw',49:'lwc1',57:'swc1',55:'ld',63:'sd',30:'lq',31:'sq',54:'lqc2',62:'sqc2'}
BC='xyzw'
def dst(x): return ''.join(c for i,c in enumerate('xyzw') if x>>(24-i)&1)
U={0x28:'add',0x29:'madd',0x2a:'mul',0x2b:'max',0x2c:'sub',0x2d:'msub',0x2e:'opmsub',0x2f:'mini'}
B={0:'add',1:'sub',2:'madd',3:'msub',4:'max',5:'mini',6:'mul'}
X={0:'adda',1:'suba',2:'madda',3:'msuba',6:'mula'}
def cop2(x):
    if not x>>25&1:
        rs=x>>21&31; n={1:'qmfc2',2:'cfc2',5:'qmtc2',6:'ctc2',8:'bc2'}.get(rs,'cop2.%d'%rs)
        return '%s %s, vf/vi%d'%(n,R[x>>16&31],x>>11&31)
    ft,fs,fd,f=x>>16&31,x>>11&31,x>>6&31,x&63
    if f<0x3c:
        if f<0x1c: return 'v%s%s.%s vf%d, vf%d, vf%d%s'%(B[f>>2],BC[f&3],dst(x),fd,fs,ft,BC[f&3])
        if f in(0x1c,0x1d,0x1e,0x1f): return '%s.%s vf%d, vf%d'%({0x1c:'vmulq',0x1d:'vmaxi',0x1e:'vmuli',0x1f:'vminii'}[f],dst(x),fd,fs)
        if f in(0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27): return '%s.%s vf%d, vf%d'%({0x20:'vaddq',0x21:'vmaddq',0x22:'vaddi',0x23:'vmaddi',0x24:'vsubq',0x25:'vmsubq',0x26:'vsubi',0x27:'vmsubi'}[f],dst(x),fd,fs)
        if f in U: return 'v%s.%s vf%d, vf%d, vf%d'%(U[f],dst(x),fd,fs,ft)
        return 'vint.%02x vi%d vi%d vi%d'%(f,fd,fs,ft)
    k=(x>>6&31)<<2|x&3
    if k>>2 in X: return 'v%s%s.%s ACC, vf%d, vf%d%s'%(X[k>>2],BC[k&3],dst(x),fs,ft,BC[k&3])
    n={0x10:'vitof0',0x11:'vitof4',0x12:'vitof12',0x13:'vitof15',0x14:'vftoi0',0x15:'vftoi4',0x16:'vftoi12',0x17:'vftoi15',0x1d:'vabs',0x1f:'vclipw',0x1c:'vmulaq',0x1e:'vmulai',0x28:'vadda',0x29:'vmadda',0x2a:'vmula',0x2c:'vsuba',0x2d:'vmsuba',0x2e:'vopmula',0x2f:'vnop',0x30:'vmove',0x31:'vmr32',0x34:'vlqi',0x35:'vsqi',0x38:'vdiv',0x39:'vsqrt',0x3a:'vrsqrt',0x3b:'vwaitq',0x3c:'vmtir',0x3d:'vmfir',0x3e:'vilwr',0x3f:'viswr',0x20:'vaddaq',0x21:'vmaddaq',0x24:'vsubaq',0x25:'vmsubaq',0x40:'vrnext'}.get(k,'v?%02x'%k)
    if n in('vdiv','vrsqrt','vsqrt'): return '%s Q, vf%d%s, vf%d%s'%(n,fs,BC[x>>21&3],ft,BC[x>>23&3])
    return '%s.%s ft=vf%d fs=vf%d'%(n,dst(x),ft,fs)
def dis(a):
    x=w(a); op=x>>26; rs,rt,rd=x>>21&31,x>>16&31,x>>11&31; im=s16(x&0xffff)
    if x==0: return 'nop'
    if op==0:
        n=SP.get(x&63,'sp%02x'%(x&63)); sa=x>>6&31
        if n[:3] in('sll','srl','sra','dsl','dsr') and n[-1]!='v': return '%s %s, %s, %d'%(n,R[rd],R[rt],sa)
        return '%s %s, %s, %s'%(n,R[rd],R[rs],R[rt])
    if op==1: return 'regimm%d %s -> %x'%(rt,R[rs],a+4+im*4)
    if op in(2,3): return '%s %x'%('j' if op==2 else 'jal',(x&0x3ffffff)<<2)
    if op in(4,5,6,7,20,21,22,23): return '%s %s, %s -> %x'%({4:'beq',5:'bne',6:'blez',7:'bgtz',20:'beql',21:'bnel',22:'blezl',23:'bgtzl'}[op],R[rs],R[rt],a+4+im*4)
    if op in I: return '%s %s, %s, 0x%x'%(I[op],R[rt],R[rs],im&0xffff)
    if op in M: return '%s %s, %d(%s)'%(M[op],('f' if op in(49,57) else 'vf' if op in(54,62) else '')+(str(rt) if op in(49,57,54,62) else R[rt]),im,R[rs])
    if op==18: return cop2(x)
    if op==17: return 'cop1 %08x rs=%d f=%02x ft=%d fs=%d fd=%d'%(x,rs,x&63,rt,rd,x>>6&31)
    return 'op%02x %08x'%(op,x)


def uses(target):
    for name in PROGRAMS:
        DATA[1], DATA[0] = program(name)
        words, high = struct.unpack(f'<{len(DATA[0]) // 4}I', DATA[0][:len(DATA[0]) & ~3]), {}
        for i, x in enumerate(words):
            a, op, rs, rt, im = DATA[1] + 4 * i, x >> 26, x >> 21 & 31, x >> 16 & 31, x & 0xFFFF
            if x == target:
                print(f'{name:8}{a:06x}  as a number in the data')
            elif op in (2, 3) and (x & 0x3FFFFFF) << 2 == target:
                print(f'{name:8}{a:06x}  {dis(a)}')
            elif op == 15:
                high[rt] = im << 16, i
            elif (op in I or op in M) and rs in high and i - high[rs][1] < 24:
                if (high[rs][0] + (im if op in (12, 13, 14) else s16(im))) & 0xFFFFFFFF == target:
                    print(f'{name:8}{a:06x}  {dis(a)}')


def main():
    p = c.parser(__doc__)
    p.add_argument('start', nargs='?')
    p.add_argument('end', nargs='?', help='address, or +<number of instructions>')
    p.add_argument('--in', dest='file', choices=list(PROGRAMS), default='main')
    p.add_argument('--ram', metavar='FILE')
    p.add_argument('--uses', metavar='ADDRESS')
    o = p.parse_args()
    if o.uses:
        return uses(int(o.uses, 16))
    if not o.end:
        p.error('from where to where?')
    if o.ram:
        DATA[:] = Path(o.ram).read_bytes(), 0
    else:
        DATA[1], DATA[0] = program(o.file)
    a = int(o.start, 16)
    end = a + 4 * int(o.end[1:]) if o.end.startswith('+') else int(o.end, 16)
    if a % 4 or a < DATA[1] or end > DATA[1] + len(DATA[0]):
        raise c.Stop(f'{o.start} to {o.end} is not inside {DATA[1]:x} to {DATA[1] + len(DATA[0]):x}')
    while a < end:
        print(f'{a:06x} {w(a):08x}  {dis(a)}')
        a += 4


if __name__ == '__main__':
    c.main(main)
