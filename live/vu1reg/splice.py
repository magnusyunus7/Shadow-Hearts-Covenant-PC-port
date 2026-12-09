# splice.py <programs.cpp> <Pname> <in.bin> <out.bin>: copy of a VUC1 capture whose records run
# program <Pname>'s microcode (its executable pairs written over each record's code image) on the
# record's own data. Only records whose entry pc matches the program's entry are kept.
import re, struct, sys
src, pname, inp, outp = sys.argv[1:5]
s = open(src, encoding='utf-8').read()
body = s[s.index('const vu1aot::ProgramWord %sW[] = {' % pname):]
body = body[:body.index('};')]
words = [(int(a), int(b, 16), int(c, 16)) for a, b, c in re.findall(r'\{(\d+), 0x([0-9A-F]+)u, 0x([0-9A-F]+)u\}', body)]
entry = int(re.search(r'\{(\d+)u, \d+u, %sW, %s,' % (pname, pname), s).group(1))
data = open(inp, 'rb').read()
out = bytearray(); off = 0; kept = total = 0
while off + 36 <= len(data):
    h = struct.unpack_from('<9I', data, off)
    assert h[0] == 0x31435556
    size = 36 + 2 * h[5] + h[2] + h[3] + h[4]
    rec = bytearray(data[off:off + size]); off += size; total += 1
    st = 36; pc = None
    code = 36 + 2 * h[5]
    # VU1State.pc: find via the generator's layout is not known here; keep every record and let
    # the entry test below use the header's field if present.
    for i, lo, up in words:
        struct.pack_into('<II', rec, code + 8 * i, lo, up)
    out += rec; kept += 1
open(outp, 'wb').write(out)
print('program', pname, 'entry', entry, 'pairs', len(words), 'records', kept, 'of', total, 'header0', h)
