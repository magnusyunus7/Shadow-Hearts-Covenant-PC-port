# battlestat.py <log>...: guest vblanks/s before and after the battle starts ("battle-ready signal
# held"; skipping the first 2 rate lines after it), and GPU sprite submissions/waits in the battle.
import re, sys
for p in sys.argv[1:]:
    pre, post, inb, gpu = [], [], False, []
    for l in open(p, errors='replace'):
        if 'battle-ready signal held' in l:
            inb = True
        m = re.search(r'guest_vblank_per_s=([\d.]+)', l)
        if m:
            (post if inb else pre).append(float(m.group(1)))
        m = re.search(r'\[gs:vulkan\] draws=(\d+) .*submissions=(\d+) submit_wait_s=([\d.]+)', l)
        if m and inb:
            gpu.append((int(m.group(1)), int(m.group(2)), float(m.group(3))))
    f = lambda a: sum(a) / len(a) if a else float('nan')
    g = ''
    if len(gpu) > 1:
        d, s, w = (gpu[-1][i] - gpu[0][i] for i in range(3))
        g = f'  battle GPU: {s} submissions, {w:.1f} s waited ({1e3 * w / max(s, 1):.2f} ms each)'
    print(f'{p.split("/")[-1]:20s} field vblank/s {f(pre[10:]):5.1f} (n={len(pre[10:])})  battle vblank/s {f(post[2:]):5.1f} (n={len(post[2:])}){g}')
