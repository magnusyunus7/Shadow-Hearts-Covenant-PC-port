# setmap.py <save> [map]: shows the save's map, or sets it (on a COPY of a save): 16-byte name at 0x220c,
# start position 0x2244-0x224b zeroed, first word = sum of all bytes from offset 4.
import struct, sys
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
assert len(d) == 12332
old = struct.unpack_from('<I', d)[0]
name = bytes(d[0x220c:0x221c]).split(b'\0')[0].decode('ascii', 'replace')
if len(sys.argv) < 3:
    print(p[-12:], name, 'sum ok' if old == sum(d[4:]) & 0xffffffff else 'SUM DIFFERS', struct.unpack_from('<2f', d, 0x2244))
    raise SystemExit
assert old == sum(d[4:]) & 0xffffffff
assert 'card-' in p.replace('\\', '/') and 'test-card' not in p
d[0x220c:0x221c] = sys.argv[2].encode('ascii').ljust(16, b'\0')
d[0x2244:0x224c] = bytes(8)
struct.pack_into('<I', d, 0, sum(d[4:]) & 0xffffffff)
open(p, 'wb').write(d)
print(name, '->', sys.argv[2])
