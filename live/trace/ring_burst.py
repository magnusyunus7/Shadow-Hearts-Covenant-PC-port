"""Find steadily changing values (the judgement ring angle) in F6 RAM bursts of the trace build.

usage: python -I ring_burst.py <dir>\\ring-1 [<dir>\\ring-2 ...] [--top N]

Each burst is <prefix>-0.ram .. <prefix>-11.ram (32 MB guest RAM at 12 consecutive game frames) plus
<prefix>.txt with the [ring] timing line of each frame. For every 32-bit word that changes over the
burst, as float and as int, it keeps the ones that move the same way nearly every frame (allowing
one wrap of 2*pi, 360, 4096 or 65536) and prints, per burst:
  address, type, first/last value, mean step per game frame, units per second of host time,
  and the step per vblank handler call.
Addresses found in more than one burst are then listed side by side with their speed ratio.
"""
import array
import math
import re
import statistics
import sys

PERIODS = (2 * math.pi, 360.0, 4096.0, 65536.0, 1.0)


def load(prefix):
    frames = []
    k = 0
    while True:
        try:
            with open(f"{prefix}-{k}.ram", "rb") as f:
                frames.append(f.read())
        except FileNotFoundError:
            break
        k += 1
    meta = []
    with open(f"{prefix}.txt") as f:
        for line in f:
            m = re.search(r"ms=([\d.]+) dt=([\d.]+) handlers=(\d+) counter=(\d+)", line)
            if m:
                meta.append((float(m[1]), float(m[2]), int(m[3]), int(m[4])))
    return frames, meta


def unwrap(steps):
    """Undo at most one wrap of a known period; returns the steps or None."""
    signs = [s > 0 for s in steps if s != 0]
    if not signs:
        return None
    pos = sum(signs)
    major = pos * 2 >= len(signs)
    odd = [i for i, s in enumerate(steps) if s != 0 and (s > 0) != major]
    if not odd:
        return steps
    if len(odd) > 1:
        return None
    i = odd[0]
    typical = statistics.median(abs(s) for s in steps if s != 0)
    for p in PERIODS:
        fixed = steps[i] + (p if major else -p)
        if abs(abs(fixed) - typical) <= 0.5 * typical + 1e-9:
            return steps[:i] + [fixed] + steps[i + 1:]
    return None


def steady(values):
    steps = [b - a for a, b in zip(values, values[1:])]
    if sum(1 for s in steps if s != 0) < len(steps) - 2:
        return None
    steps = unwrap(steps)
    if steps is None:
        return None
    nz = [abs(s) for s in steps if s != 0]
    med = statistics.median(nz)
    if med == 0:
        return None
    # each frame's step within 4x of the median: rules out noise, allows frame-time variation
    if any(s != 0 and not (med / 4 <= abs(s) <= med * 4) for s in steps):
        return None
    return steps


def scan(prefix, top):
    frames, meta = load(prefix)
    n = len(frames)
    if n < 4:
        sys.exit(f"{prefix}: only {n} frames")
    ints = [memoryview(f).cast("i") for f in frames]
    flts = [memoryview(f).cast("f") for f in frames]
    first, last, mid = ints[0], ints[-1], ints[n // 2]
    changed = [i for i, (a, b, c) in enumerate(zip(first, mid, last)) if a != b and b != c]
    span_ms = meta[-1][0] - meta[0][0] if len(meta) >= n else float("nan")
    handlers = sum(m[2] for m in meta[1:n]) if len(meta) >= n else 0
    print(f"== {prefix}: {n} frames, {span_ms:.1f} ms, {handlers} vblank handler calls, "
          f"{len(changed)} words changed between first/mid/last")
    if meta:
        print("   dt per frame:", " ".join(f"{m[1]:.0f}" for m in meta[1:n]),
              "| handlers:", " ".join(str(m[2]) for m in meta[1:n]))
    found = {}
    for i in changed:
        for kind, src in (("f32", flts), ("i32", ints)):
            vals = [src[k][i] for k in range(n)]
            if kind == "f32" and not all(math.isfinite(v) and 1e-6 < abs(v) < 1e6 or v == 0 for v in vals):
                continue
            if kind == "i32" and not all(abs(v) < 1 << 24 for v in vals):
                continue
            steps = steady(vals)
            if steps is None:
                continue
            total = sum(steps)
            per_frame = total / (n - 1)
            per_sec = total / span_ms * 1000 if span_ms > 0 else float("nan")
            per_h = total / handlers if handlers else float("nan")
            spread = statistics.pstdev(steps) / (abs(per_frame) or 1)
            found[(i * 4, kind)] = (vals[0], vals[-1], per_frame, per_sec, per_h, spread)
    rows = sorted(found.items(), key=lambda kv: kv[1][5])
    print(f"   {len(rows)} steady values (most even steps first):")
    print("   address   type  first        last         step/frame   per second   per handler  spread")
    for (addr, kind), (a, b, pf, ps, ph, sp) in rows[:top]:
        print(f"   {addr:08x}  {kind}  {a:<12.6g} {b:<12.6g} {pf:<12.6g} {ps:<12.6g} {ph:<12.6g} {sp:.2f}")
    return found


def main():
    args = sys.argv[1:]
    top = 40
    if "--top" in args:
        j = args.index("--top")
        top = int(args[j + 1])
        del args[j:j + 2]
    if not args:
        sys.exit(__doc__)
    results = [(p, scan(p, top)) for p in args]
    if len(results) > 1:
        common = set(results[0][1])
        for _, r in results[1:]:
            common &= set(r)
        print(f"== {len(common)} steady values present in every burst (per second, then ratio to the first):")
        for key in sorted(common, key=lambda k: results[0][1][k][5]):
            speeds = [r[key][3] for _, r in results]
            ratios = " ".join(f"{s / speeds[0]:.2f}" if speeds[0] else "-" for s in speeds[1:])
            print(f"   {key[0]:08x} {key[1]}  " + " ".join(f"{s:<12.6g}" for s in speeds) + f"  ratio {ratios}")


if __name__ == "__main__":
    main()
