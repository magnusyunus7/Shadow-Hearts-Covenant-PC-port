// heap_fuzz: the original list of all blocks (ps2_runtime.cpp) against GuestHeapIndex on random calls; every address and
// the whole free list compared. Then both timed on a fragmented heap.
#include "heap_index.h"
#include <chrono>
#include <cstdio>
#include <random>
struct B { uint32_t addr, size; bool free; };
struct Old
{
    std::vector<B> b;
    void reset(uint32_t a, uint32_t l) { b.assign(1, {a, l - a, true}); }
    void merge() { for (size_t i = 1; i < b.size();) if (b[i-1].free && b[i].free && b[i-1].addr + b[i-1].size == b[i].addr) { b[i-1].size += b[i].size; b.erase(b.begin() + i); } else ++i; }
    uint32_t alloc(uint32_t size, uint32_t al)
    {
        for (size_t i = 0; i < b.size(); ++i)
        {
            const B x = b[i]; if (!x.free) continue;
            const uint32_t a = (x.addr + al - 1) & ~(al - 1); if (a < x.addr) continue;
            const uint64_t e = uint64_t(x.addr) + x.size, ae = uint64_t(a) + size; if (a > e || ae > e) continue;
            std::vector<B> r; if (a > x.addr) r.push_back({x.addr, a - x.addr, true}); r.push_back({a, size, false}); if (ae < e) r.push_back({uint32_t(ae), uint32_t(e - ae), true});
            b.erase(b.begin() + i); b.insert(b.begin() + i, r.begin(), r.end()); return a;
        }
        return 0;
    }
    int find(uint32_t a) { for (size_t i = 0; i < b.size(); ++i) if (!b[i].free && b[i].addr == a) return int(i); return -1; }
    void free(uint32_t a) { const int i = find(a); if (i >= 0) { b[i].free = true; merge(); } }
    bool resize(uint32_t a, uint32_t n)
    {
        const int i = find(a); const uint32_t o = b[i].size;
        if (n <= o) { if (n < o) { b[i].size = n; b.insert(b.begin() + i + 1, B{a + n, o - n, true}); merge(); } return true; }
        if (size_t(i) + 1 < b.size() && b[i+1].free && a + o == b[i+1].addr && uint64_t(o) + b[i+1].size >= n)
        { const uint32_t x = n - o; b[i].size = n; if (b[i+1].size == x) b.erase(b.begin() + i + 1); else { b[i+1].addr += x; b[i+1].size -= x; } return true; }
        return false;
    }
};
static bool same(const Old &o, const GuestHeapIndex &n)
{
    size_t f = 0; for (const B &x : o.b) if (x.free) { if (f >= n.freeAddr.size() || n.freeAddr[f] != x.addr || n.freeSize[f] != x.size) return false; ++f; } else if (n.sizeOf(x.addr) != x.size) return false;
    return f == n.freeAddr.size();
}
int main()
{
    std::mt19937 g(7); uint64_t ops = 0, bad = 0, full = 0, big = 0;
    for (int round = 0; round < 400; ++round)
    {
        const uint32_t base = 0x700000 + (g() % 64) * 16, lim = base + (round % 4 == 0 ? 0x8000u : round % 4 == 1 ? 0x40000u : 0x1000000u) + (round % 7 == 0 ? g() % 16 : 0);
        Old o; GuestHeapIndex n; o.reset(base, lim); n.reset(base, lim, 32u << 20); std::vector<uint32_t> live;
        for (int k = 0; k < 3000; ++k, ++ops)
        {
            const uint32_t r = g() % 100, size = ((g() % (r % 5 == 0 ? 20000 : 200)) + 16) & ~15u, al = g() % 6 ? 16u : 16u << (g() % 9);
            if (r < 52 || live.empty()) { const uint32_t a = o.alloc(size, al), c = n.alloc(size, al); if (a != c) ++bad; if (!a) ++full; else { live.push_back(a); if (al > 16) ++big; } }
            else if (r < 90) { const size_t i = g() % live.size(); const uint32_t a = live[i]; live[i] = live.back(); live.pop_back(); o.free(a); n.free(a); }
            else if (r < 98) { const uint32_t a = live[g() % live.size()]; if (o.resize(a, size) != n.resize(a, size)) ++bad; }
            else { const uint32_t a = base + (g() % 4096); if ((o.find(a) >= 0) != (n.sizeOf(a) != 0)) ++bad; if (o.find(a) < 0) { o.free(a); n.free(a); } }
            if (k % 50 == 0 && !same(o, n)) ++bad;
        }
        if (!same(o, n)) ++bad;
    }
    std::printf("%llu random calls (%llu found no room, %llu with a larger alignment): %llu differences\n", ops, full, big, bad);
    return bad ? 1 : 0;
}
