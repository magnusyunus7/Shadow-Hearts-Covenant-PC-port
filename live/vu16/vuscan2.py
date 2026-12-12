# vuscan2.py <file> <array>: fixed-address (base vi0) VU1 loads and stores of a program, with pair index.
import re, sys
src = open(sys.argv[1]).read().splitlines(); name = sys.argv[2]
start = next(i for i, l in enumerate(src) if re.match(r'\s*const vu1aot::ProgramWord ' + re.escape(name) + r'\[\] = \{', l))
ws = []
for l in src[start + 1:]:
    m = re.match(r'\s*\{(\d+), 0x([0-9A-F]+)u, 0x([0-9A-F]+)u\}', l)
    if not m: break
    ws.append((int(m.group(1)), int(m.group(2), 16), int(m.group(3), 16)))
ld = {}; st = {}
for pc, lo, up in ws:
    op = lo >> 25; r16 = (lo >> 16) & 31; r11 = (lo >> 11) & 31; q = lo & 0x3ff
    if op == 0 and r11 == 0: ld.setdefault(q, []).append(f'{pc}:LQ vf{r16}')
    if op == 4 and r11 == 0: ld.setdefault(q, []).append(f'{pc}:ILW vi{r16}')
    if op == 1 and r16 == 0: st.setdefault(q, []).append(f'{pc}:SQ vf{r11}')
    if op == 5 and r11 == 0: st.setdefault(q, []).append(f'{pc}:ISW vi{r16}')
print(name, 'stores:', {hex(k): v for k, v in sorted(st.items())})
print(name, 'loads of stored:', {hex(k): v for k, v in sorted(ld.items()) if k in st})
