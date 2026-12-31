// offline: test.exe dump.ram ... : the list code of drawguard.h on real memory dumps
#include "drawguard.h"
#include <chrono>
#include <cstdio>
#include <vector>
using namespace drawguard;
static std::vector<uint32_t> walk(const uint8_t *m, uint32_t heads, uint32_t l)
{
    std::vector<uint32_t> v;
    for (uint32_t n = get(m, heads + 12u * l); address(n) && v.size() < 5000; n = get(m, n)) v.push_back(n);
    return v;
}
int main(int c, char **a)
{
    int bad = 0;
    for (int i = 1; i < c; ++i)
    {
        FILE *f = std::fopen(a[i], "rb"); if (!f) return 1;
        std::vector<uint8_t> o(0x2000000); size_t got = std::fread(o.data(), 1, o.size(), f); std::fclose(f);
        if (got != o.size()) continue;
        std::vector<uint8_t> w = o;
        uint32_t hl = 0, h = hiddenHeads(o.data(), hl), dead = 0, nodes = 0, checks = 0, wrong = 0;
        for (int set = 0; set < 2; ++set)
        {
            const uint32_t heads = set ? h : kHeads, layers = set ? hl : kLayers;
            if (!heads) continue;
            for (uint32_t l = 0; l < layers; ++l)
                for (uint32_t n : walk(o.data(), heads, l))
                {
                    ++nodes; const uint32_t obj = get(o.data(), n + 8); dead += drawFunction(o.data(), obj) == 0u;
                    // delete this object: all its nodes go, every other node stays in order, back links and counts fit
                    std::memcpy(w.data(), o.data(), w.size());
                    uint32_t where = kNoLayer, hits = remove(w.data(), kHeads, kLayers, obj, where) + (h ? remove(w.data(), h, hl, obj, where) : 0u), expect = 0;
                    for (int s2 = 0; s2 < 2; ++s2)
                    {
                        const uint32_t hh = s2 ? h : kHeads, ll = s2 ? hl : kLayers;
                        if (!hh) continue;
                        for (uint32_t q = 0; q < ll; ++q)
                        {
                            std::vector<uint32_t> want; uint32_t gone = 0;
                            for (uint32_t x : walk(o.data(), hh, q)) if (get(o.data(), x + 8) == obj) ++gone; else want.push_back(x);
                            expect += gone; ++checks;
                            const std::vector<uint32_t> have = walk(w.data(), hh, q);
                            bool ok = have == want;
                            uint32_t prev = kHeads + 12u * q;
                            for (uint32_t x : have) { ok = ok && get(w.data(), x + 4) == prev; prev = x; }
                            if (gone) ok = ok && get(w.data(), kCounts + 4u * q) == get(o.data(), kCounts + 4u * q) - gone;
                            wrong += !ok;
                        }
                    }
                    wrong += hits != expect || hits != uint32_t(o[(obj + 0xC) & 0x1FFFFFF] >> 5);
                }
        }
        auto t0 = std::chrono::steady_clock::now(); uint32_t s = 0;
        for (int r = 0; r < 100000; ++r)
            for (uint32_t l = 0; l < kLayers; ++l)
                for (uint32_t n = get(o.data(), kHeads + 12u * l); address(n); n = get(o.data(), n)) s += drawFunction(o.data(), get(o.data(), n + 8)) != 0u;
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 100000;
        std::printf("%-60.60s hidden %u nodes %u without draw function %u checks %u wrong %u | %.0f ns per frame (%u)\n", a[i] + (std::strlen(a[i]) > 60 ? std::strlen(a[i]) - 60 : 0), h ? 1u : 0u, nodes, dead, checks, wrong, ns, s & 1);
        bad += wrong != 0;
    }
    return bad;
}
