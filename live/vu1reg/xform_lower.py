# xform_lower.py <in.cpp> <out.cpp>: FCEQ/FCAND/FCOR, DIV, MTIR and MFP through the inline lowerI.
import re, sys
s = open(sys.argv[1], encoding='utf-8').read()
n = 0
def sub(m):
    global n
    v = int(m.group(1), 16)
    hi = (v >> 25) & 0x7F
    funct = v & 0x3F
    funct2 = (v & 3) | ((v >> 4) & 0x7C)
    if hi in (0x10, 0x12, 0x13) or (hi == 0x40 and funct >= 0x3C and funct2 in (0x38, 0x3C, 0x64)):
        n += 1
        return 'vu1aot::lowerI<0x' + m.group(1) + 'u>'
    return m.group(0)
s = re.sub(r'vu1aot::lowerT<0x([0-9A-F]+)u>', sub, s)
open(sys.argv[2], 'w', encoding='utf-8').write(s)
print('lower ops inlined', n)
