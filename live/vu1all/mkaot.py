# mkaot.py <imgdir> <out.bin> [programs.cpp...]: AOT1 records (aot_gen input) for every image at the entries the
# game's programs use, plus the pair after every E-bit stop that still has code behind it (an MSCNT resumes there).
import sys, struct, glob
out = bytearray(); n = 0
for f in sorted(glob.glob(sys.argv[1] + '/img*.bin')):
    g = int(f[-6:-4]); im = open(f, 'rb').read()
    top = max(a for a in range(2048) if im[a * 8:a * 8 + 8] != bytes(8)) * 8 + 8
    es = [0x0, 0x168, 0x170, 0x1e8] if g < 20 else [0x0, 0x8, 0x10, 0x20] if g > 20 else [0x0]
    for a in range(top // 8 if g >= 20 else 0): # (images 0-19: the code after the main stop is its own subroutines)
        if struct.unpack_from('<I', im, a * 8 + 4)[0] & 0x40000000:
            if a * 8 + 16 < top and a * 8 + 16 not in es: es.append(a * 8 + 16)
    for e in es:
        if (g, e) in ((21, 0x3b8), (22, 0x820)): continue # past the code: only slides through empty memory
        out += struct.pack('<II', 0x31544F41, e) + im; n += 1
open(sys.argv[2], 'wb').write(out); print(n, 'records')
