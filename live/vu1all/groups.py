# groups.py <mpg.txt> <exe> <programs.cpp>: group consecutive MPG uploads into code images; which translated programs each holds.
import sys, re, struct
d = open(sys.argv[2], 'rb').read(); src = open(sys.argv[3]).read()
ups = [(int(m[1], 16), int(m[2], 16), int(m[3])) for m in re.finditer(r'(0x\w+) dest (0x\w+) pairs (\d+)', open(sys.argv[1]).read())]
groups = []
for off, dest, n in ups:
    if dest == 0: groups.append([])
    groups[-1].append((off, dest, n))
rows = re.findall(r'\{(\d+)u, (\d+)u, ((?:\w+::)?P\d+)W, (?:\w+::)?P\d+, (0x[0-9A-F]+)ull\}', src)
def words(name):
    ns, p = name.split('::') if '::' in name else ('', name)
    t = src[src.index('namespace ' + ns + '\n'):] if ns else src
    b = re.search(r'ProgramWord ' + p + r'W\[\] = \{\n(.*?)\n\};', t, re.S).group(1)
    return [tuple(int(x, 0) for x in re.findall(r'(0x[0-9A-F]+|\d+)u?', l)[:3]) for l in b.split('\n')]
tab = [(i, int(e), int(c), nm, words(nm)) for i, (e, c, nm, k) in enumerate(rows)]
seen = set()
for g, parts in enumerate(groups):
    img = bytearray(0x4000); top = 0
    for off, dest, n in parts:
        img[dest:dest + n * 8] = d[off + 4: off + 4 + n * 8]; top = max(top, dest + n * 8)
    have = [(i, e) for i, e, c, nm, w in tab if all(struct.unpack_from('<II', img, a * 8) == (lo, up) for a, lo, up in w)]
    seen |= {i for i, e in have}
    ends = [a * 8 for a in range(top // 8) if struct.unpack_from('<I', img, a * 8 + 4)[0] & 0x40000000]
    print(f'group {g:2d} @{parts[0][0]:#x} top {top:#06x} ({top // 8} pairs)  translated: ' + (' '.join(f'#{i}@{e:#x}' for i, e in have) or 'NONE') +
          f'  E-bit->next: {" ".join(hex(x + 16) for x in ends)}')
    open(f'{sys.argv[4]}/img{g:02d}.bin', 'wb').write(img)
print('translated but not found:', [f'#{i}@{e:#x} {c}w' for i, e, c, nm, w in tab if i not in seen])
