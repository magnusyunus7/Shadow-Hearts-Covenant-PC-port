# test_ticks.py: the fast tick arithmetic of patch_eetimer2.py equals the old one.
import random
E = 294912000
HZ = [147456000, 9216000, 576000]
SH = [1, 5, 9]
def old(c, r, hz):
    w, rc = divmod(c, E); sc = rc * hz + r
    return w * hz + sc // E, sc % E
def new(c, r, clks):
    hz = HZ[clks]; k = r // hz; assert k * hz == r
    t = c + k
    return t >> SH[clks], (t & ((1 << SH[clks]) - 1)) * hz
rnd = random.Random(1)
n = 0
for clks in range(3):
    r = 0
    for i in range(300000):
        c = rnd.choice([rnd.randint(1, 64), rnd.randint(1, 20000), rnd.randint(1, 5 * E)])
        a = old(c, r, HZ[clks]); b = new(c, r, clks)
        assert a == b, (clks, c, r, a, b)
        r = a[1]; n += 1
print('ok', n)
