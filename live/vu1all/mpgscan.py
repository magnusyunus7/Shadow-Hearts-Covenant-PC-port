# mpgscan.py <file>...: VIF MPG uploads (VU1 microcode) in game files. An MPG code is cmd 0x4A (0xCA with the
# interrupt bit), num = pairs (0 = 256), imm = destination in pairs, followed by num * 8 bytes.
# A candidate counts when the destination fits in 2048 pairs, the data is in the file and looks like microcode.
import sys, struct, os
def plausible(d):
    # upper words: bits 25/26 rarely set, no unknown special ops; count pairs whose upper is NOP or a known op
    good = 0; n = len(d) // 8
    for i in range(n):
        lo, up = struct.unpack_from('<II', d, i * 8)
        if up & 0x06000000: continue
        op = up & 0x3F
        if op >= 0x3C:
            sp = (up & 3) | ((up >> 4) & 0x7C)
            if sp <= 0x2F or sp == 0x2F: good += 1
        elif op <= 0x2F: good += 1
    return good / n
for path in sys.argv[1:]:
    d = open(path, 'rb').read(); n = 0
    for off in range(0, len(d) - 8, 4):
        c = struct.unpack_from('<I', d, off)[0]
        if (c >> 24) & 0x7F != 0x4A: continue
        num = (c >> 16) & 0xFF or 256; imm = c & 0xFFFF
        if imm + num > 2048 or off + 4 + num * 8 > len(d): continue
        if (off + 4) % 8: continue
        body = d[off + 4: off + 4 + num * 8]
        q = plausible(body)
        ups = sum(1 for i in range(num) if struct.unpack_from('<I', body, i * 8 + 4)[0] in (0x2FF, 0x400002FF, 0x800002FF))
        if q < 0.97 or num < 2 or ups == 0: continue
        n += 1
        print(f'{os.path.basename(path)} {off:#x} dest {imm * 8:#06x} pairs {num} nop-upper {ups} q {q:.2f}')
    print(os.path.basename(path), n, 'uploads')
