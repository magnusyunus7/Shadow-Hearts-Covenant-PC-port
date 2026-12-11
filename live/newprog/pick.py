# pick.py <programs.cpp> <name> <out.bin> <captures...>: VUC1 records whose code holds every word of program <name>.
import sys, re, struct
src = open(sys.argv[1]).read(); name = sys.argv[2]
m = re.search(r'const vu1aot::ProgramWord ' + name + r'W\[\] = \{\n(.*?)\n\};', src, re.S)
words = [tuple(int(x, 0) for x in re.findall(r'(0x[0-9A-F]+|\d+)u?', l)[:3]) for l in m.group(1).split('\n')]
out = bytearray(); n = 0; tot = 0
for path in sys.argv[4:]:
    d = open(path, 'rb').read(); off = 0
    while off < len(d):
        h = struct.unpack_from('<9I', d, off); cb, db, gb, ss = h[2], h[3], h[4], h[5]
        size = 36 + 2 * ss + cb + db + gb; code = d[off + 36 + 2 * ss: off + 36 + 2 * ss + cb]
        tot += 1
        if all(struct.unpack_from('<II', code, i * 8) == (lo, up) for i, lo, up in words):
            out += d[off:off + size]; n += 1
        off += size
open(sys.argv[3], 'wb').write(out); print(f'{n} of {tot} records', len(words), 'words')
