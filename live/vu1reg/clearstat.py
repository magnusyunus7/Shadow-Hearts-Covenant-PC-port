# clearstat.py <in.bin> <out.bin>: VUC1 records with the initial status register cleared
# (sticky flags not yet set: exercises the non-saturated paths).
import struct, sys
data = bytearray(open(sys.argv[1], 'rb').read()); off = 0; n = 0
while off + 36 <= len(data):
    h = struct.unpack_from('<9I', data, off)
    assert h[0] == 0x31435556
    st = off + 36
    struct.pack_into('<I', data, st + 620, 0)
    off += 36 + 2 * h[5] + h[2] + h[3] + h[4]; n += 1
open(sys.argv[2], 'wb').write(data); print('records', n)
