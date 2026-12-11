# filter.py <all.bin> <programs.cpp> <out.bin>: run after aot_gen on all.bin: keep the records whose program key is not in programs.cpp.
import re, sys, subprocess, struct
d = open(sys.argv[1], 'rb').read(); have = set(re.findall(r'(0x[0-9A-F]+)ull\}', open(sys.argv[2]).read()))
gen = sys.argv[4]; R = 8 + 0x4000; out = bytearray(); got = set()
for o in range(0, len(d), R):
    open('one.bin', 'wb').write(d[o:o + R])
    subprocess.run([gen, 'one.cpp', 'one.bin'], check=True, capture_output=True)
    k = re.findall(r'(0x[0-9A-F]+)ull\}', open('one.cpp').read())
    if k and k[0] not in have and k[0] not in got and k[0] != '0x0':
        got.add(k[0]); out += d[o:o + R]; print(len(got) - 1, 'img rec', o // R, 'entry', hex(struct.unpack_from('<I', d, o + 4)[0]), k[0])
open(sys.argv[3], 'wb').write(out)
