# annot.py <asm> <prof>...: per-instruction sample counts for a disassembled range, hottest
# windows with context.
import re, sys, collections
asm = sys.argv[1]; profs = sys.argv[2:]
hits = collections.Counter()
for p in profs:
    for line in open(p):
        if line.startswith('#'): continue
        n, rip = line.split(); hits[int(rip, 16) + 0x140000000] += int(n)
rows = []
for line in open(asm, errors='replace'):
    m = re.match(r'\s+([0-9A-F]{16}): ((?:[0-9A-F]{2} )+)\s*(.*)', line)
    if m: rows.append([int(m.group(1), 16), m.group(3).strip(), 0])
idx = {r[0]: i for i, r in enumerate(rows)}
for a, n in hits.items():
    if a in idx: rows[idx[a]][2] += n
tot = sum(r[2] for r in rows)
print('samples in range', tot, 'instructions', len(rows))
ops = collections.Counter()
for i, r in enumerate(rows):
    # a sample at an address is usually charged to the instruction before it (skid); attribute to previous
    if r[2] and i: ops[rows[i - 1][1].split()[0]] += r[2]
print('by previous opcode:', ops.most_common(25))
# hottest 40-instruction windows
win = 40
sums = [0]*(len(rows)+1)
for i, r in enumerate(rows): sums[i+1] = sums[i] + r[2]
best = sorted(range(0, len(rows)-win), key=lambda i: -(sums[i+win]-sums[i]))
shown = []
for i in best:
    if any(abs(i-j) < win for j in shown): continue
    shown.append(i)
    if len(shown) > 3: break
    print('---- window', hex(rows[i][0]), sums[i+win]-sums[i])
    for r in rows[i:i+win]: print(f'{r[2]:4d}  {r[1]}')
