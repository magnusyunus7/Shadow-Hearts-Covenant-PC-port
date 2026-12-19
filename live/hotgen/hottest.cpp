// hottest.cpp: hotgen.py's functions against the recompiler's, offline. Both run from the same random registers on a copy
// of the same RAM dump; guest calls, checkpoints and accesses outside RAM are faked the same way for both and compared
// (order, arguments, all registers), then the final registers and all memory written.
// hottest <ram dump> <runs per function> <seed> [k n | name]
// HOTREC=<file.reg>: start from the registers recorded in the game with that RAM dump (rec/hot_swap.cpp) instead of random ones; of each four runs
// one uses them as they are, the others with 1 to 3 registers changed. Functions without a recorded call are left out.
#include "hot.h"
#include "ps2_log.h"
#include <windows.h>
#include <atomic>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
namespace ps2_log { void (*g_ps2xFnEntryHook)(const char *) = nullptr; }
uint8_t g_hotCov[65536];
#include "units.inc"
static const uint32_t kRam = 32u << 20;
static uint8_t *g_master, *g_mem[2];
struct Rng { uint64_t s; uint64_t n() { s += 0x9E3779B97F4A7C15ull; uint64_t z = s; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); } uint32_t u(uint32_t k) { return uint32_t(n() % k); } };
struct Ev { char k; uint32_t a, b, c; uint64_t h; bool operator==(const Ev &o) const { return k == o.k && a == o.a && b == o.b && c == o.c && h == o.h; } };
static Rng g_rng; static std::vector<Ev> g_ev; static int g_checks; static uint32_t g_stack;
static uint64_t hashCtx(const R5900Context *c)
{
    const uint8_t *p = reinterpret_cast<const uint8_t *>(c); uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < sizeof(*c); i += 8)
    {
        if (i == (offsetof(R5900Context, branch_pc) & ~size_t(7))) { uint8_t t[8]; memcpy(t, p + i, 8); memset(t + (offsetof(R5900Context, branch_pc) & 7), 0, 4); uint64_t v; memcpy(&v, t, 8); h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29; continue; }
        uint64_t v; memcpy(&v, p + i, 8); h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29;
    }
    return h;
}
static uint32_t pointer(Rng &r)
{
    for (int i = 0; i < 400; ++i) { uint32_t v; memcpy(&v, g_master + (r.u(kRam / 4) << 2), 4); if (v >= 0x100000u && v < kRam - 65536u && (v & 3u) == 0u) return v; }
    return 0x800000u + (r.u(1u << 20) << 2);
}
static std::vector<uint32_t> g_dict; // the numbers the function's own instructions compare with and add
static void dictionary(uint32_t start, uint32_t end)
{
    g_dict.clear();
    for (uint32_t a = start; a < end && a < kRam; a += 4)
    {
        uint32_t w; memcpy(&w, g_master + a, 4); const uint32_t op = w >> 26, im = w & 0xFFFFu;
        if (op == 15) g_dict.push_back(im << 16);
        else if (op >= 8 && op <= 14 && ((w >> 21) & 31u) != 29u) { const uint32_t v = op < 12 ? uint32_t(int32_t(int16_t(im))) : im; g_dict.push_back(v); if (op == 10 || op == 11) { g_dict.push_back(v - 1u); g_dict.push_back(v + 1u); } }
    }
    if (g_dict.empty()) g_dict.push_back(1);
}
static uint64_t reg(Rng &r)
{
    if (r.u(100) < 30) { const uint32_t v = g_dict[r.u(uint32_t(g_dict.size()))]; return uint64_t(int64_t(int32_t(r.u(8) ? v : uint32_t(-int32_t(v))))); }
    const uint32_t k = r.u(100);
    if (k < 45) return pointer(r);
    if (k < 70) return r.u(40);
    if (k < 76) return uint64_t(int64_t(int32_t(-int32_t(r.u(8)))));
    if (k < 81) return 0x70000000u + (r.u(4096) << 2);
    if (k < 90) return uint64_t(int64_t(int32_t(r.n())));
    if (k < 93) return r.n();
    if (k < 96) { float f = float(int(r.u(2000)) - 1000) / 16.0f; return uint64_t(int64_t(std::bit_cast<int32_t>(f))); }
    return 0;
}
static float flt(Rng &r)
{
    const uint32_t k = r.u(100);
    if (k < 60) return float(int(r.u(20000)) - 10000) / 64.0f;
    if (k < 70) return 0.0f;
    if (k < 75) return 1.0f;
    if (k < 80) return float(int(r.u(8)) - 3);
    if (k < 84) return -0.0f;
    if (k < 90) return std::bit_cast<float>(int32_t(r.u(500)));       // an integer
    return std::bit_cast<float>(uint32_t(r.n()) & 0xFF7FFFFFu);       // anything the PS2 has as a number
}
static __m128i q(Rng &r, uint64_t low) { return _mm_set_epi64x(int64_t(r.u(3) ? 0 : r.n()), int64_t(low)); }
static void scramble(R5900Context *c, Rng &r) // what a called function may change
{
    for (int i : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25}) c->r[i] = q(r, reg(r));
    for (int i = 0; i < 20; ++i) c->f[i] = flt(r);
    c->fcr31 = uint32_t(r.n()) & 0x0083FFFFu; c->lo = r.n(); c->hi = r.n();
    for (int i = 1; i < 32; ++i) c->vu0_vf[i] = _mm_set_ps(flt(r), flt(r), flt(r), flt(r));
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram, R5900Context *ctx, uint32_t t, uint32_t s, uint32_t f, GuestBranchKind kind, const char *)
{
    g_ev.push_back({'C', t, s, f ^ (uint32_t(kind) << 28), hashCtx(ctx)});
    const bool call = kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall;
    if (!call) { ctx->pc = t; return false; }
    if (g_rng.u(60) == 0 || g_ev.size() > 20000) { ctx->pc = t + 8; scramble(ctx, g_rng); return false; }
    scramble(ctx, g_rng);
    for (int i = 0; i < 4; ++i) { uint32_t a = g_rng.u(2) ? g_stack + (g_rng.u(256) << 2) : (pointer(g_rng) + (g_rng.u(16) << 2)); const uint32_t v = uint32_t(reg(g_rng)); memcpy(rdram + (a & (kRam - 4)), &v, 4); }
    ctx->pc = f; return true;
}
bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    g_ev.push_back({'K', cycles, 0, 0, 0});
    return --g_checks <= 0;
}
static void mem(char k, uint32_t a, const R5900Context *c, uint64_t lo, uint64_t hi, uint32_t size) { g_ev.push_back({k, a, c->pc, size | (c->in_delay_slot ? 256u : 0u) | (c->in_delay_slot && c->branch_pc != c->pc - 4u ? 512u : 0u), lo * 31u ^ hi}); }
uint8_t PS2Runtime::Load8(uint8_t *, R5900Context *c, uint32_t a) { mem('L', a, c, 0, 0, 1); return uint8_t(reg(g_rng)); }
uint16_t PS2Runtime::Load16(uint8_t *, R5900Context *c, uint32_t a) { mem('L', a, c, 0, 0, 2); return uint16_t(reg(g_rng)); }
uint32_t PS2Runtime::Load32(uint8_t *, R5900Context *c, uint32_t a) { mem('L', a, c, 0, 0, 4); return uint32_t(reg(g_rng)); }
uint64_t PS2Runtime::Load64(uint8_t *, R5900Context *c, uint32_t a) { mem('L', a, c, 0, 0, 8); return reg(g_rng); }
__m128i PS2Runtime::Load128(uint8_t *, R5900Context *c, uint32_t a) { mem('L', a, c, 0, 0, 16); const uint64_t h = g_rng.n(); return _mm_set_epi64x(int64_t(h), int64_t(reg(g_rng))); }
void PS2Runtime::Store8(uint8_t *, R5900Context *c, uint32_t a, uint8_t v) { mem('S', a, c, v, 0, 1); }
void PS2Runtime::Store16(uint8_t *, R5900Context *c, uint32_t a, uint16_t v) { mem('S', a, c, v, 0, 2); }
void PS2Runtime::Store32(uint8_t *, R5900Context *c, uint32_t a, uint32_t v) { mem('S', a, c, v, 0, 4); }
void PS2Runtime::Store64(uint8_t *, R5900Context *c, uint32_t a, uint64_t v) { mem('S', a, c, v, 0, 8); }
void PS2Runtime::Store128(uint8_t *, R5900Context *c, uint32_t a, __m128i v) { mem('S', a, c, uint64_t(_mm_cvtsi128_si64(v)), uint64_t(_mm_extract_epi64(v, 1)), 16); }
void PS2Runtime::SignalException(R5900Context *c, PS2Exception e) { g_ev.push_back({'X', uint32_t(e), c->pc, 0, hashCtx(c)}); }
static uint64_t pages(int i, std::vector<void *> &v) { ULONG_PTR n = v.size(); DWORD g; if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, g_mem[i], kRam + 65536, v.data(), &n, &g)) abort(); return n; }
// Loops over a list that random data closed into a ring end when the memory turns to zeros; such a run is not compared.
static std::atomic<uint64_t> g_began{0}; static std::atomic<bool> g_cut{false}, g_clearing{false};
static void watchdog() { for (;;) { Sleep(200); const uint64_t b = g_began; if (b && GetTickCount64() - b > 1500) { g_clearing = true; if (g_began == b) { g_cut = true; memset(g_mem[0], 0, kRam); memset(g_mem[1], 0, kRam); } g_clearing = false; } } }
int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    g_master = (uint8_t *)VirtualAlloc(nullptr, kRam + 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    FILE *f = fopen(argv[1], "rb"); if (!f || fread(g_master, 1, kRam, f) != kRam) return 3; fclose(f);
    for (auto &m : g_mem) { m = (uint8_t *)VirtualAlloc(nullptr, kRam + 65536, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE); memcpy(m, g_master, kRam); }
    std::vector<void *> pg((kRam + 65536) / 4096); pages(0, pg); pages(1, pg);
    std::thread(watchdog).detach(); int cut = 0;
    const int runs = atoi(argv[2]); const uint64_t seed = strtoull(argv[3], nullptr, 10); int part = 0, parts = 1; std::string only;
    if (argc == 6) { part = atoi(argv[4]); parts = atoi(argv[5]); } else if (argc == 5) only = argv[4];
    PS2Runtime *rt = reinterpret_cast<PS2Runtime *>(VirtualAlloc(nullptr, sizeof(PS2Runtime) + 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    std::vector<R5900Context> recs;
    if (const char *p = getenv("HOTREC")) { FILE *q2 = fopen(p, "rb"); if (!q2) return 4; R5900Context x; while (fread(&x, sizeof x, 1, q2) == 1) recs.push_back(x); fclose(q2); if (recs.empty()) return 5; }
    int index = 0, bad = 0, total = 0; uint64_t allCov = 0, allBlocks = 0, calls = 0; static R5900Context c[2], start;
    for (const HotUnit *u : kUnits) for (uint32_t k = 0; k < u->count; ++k, ++index)
    {
        const HotFunction &h = u->list[k]; if (index % parts != part || (!only.empty() && only != h.name)) continue;
        std::vector<const R5900Context *> mine;
        for (const R5900Context &x : recs) if (x.pc >= h.start && x.pc < h.end) for (uint32_t i = 0; i < h.entryCount; ++i) if (h.entries[i] == x.pc) { mine.push_back(&x); break; }
        if (!recs.empty() && mine.empty()) continue;
        memset(g_hotCov, 0, sizeof g_hotCov); int diff = 0; dictionary(h.start, h.end);
        for (int r = 0; r < runs; ++r)
        {
            Rng g{seed * 1000003u + h.start * 7919ull + uint64_t(r) * 104729u}; const uint64_t fake = g.n();
            memset(&start, 0, sizeof start); start.vu0_q = 1.0f; start.cop0_status = 0x10001;
            for (int i = 1; i < 32; ++i) start.r[i] = q(g, reg(g));
            g_stack = 0x1F00000u + (g.u(1024) << 4); start.r[29] = q(g, g_stack); start.r[28] = q(g, HOT_GP); start.r[31] = q(g, 0x200008u);
            for (float &x : start.f) x = flt(g); start.fcr31 = uint32_t(g.n()) & 0x0083FFFFu; start.f_acc = flt(g);
            for (int i = 1; i < 32; ++i) start.vu0_vf[i] = _mm_set_ps(flt(g), flt(g), flt(g), flt(g)); start.vu0_vf[0] = _mm_set_ps(1, 0, 0, 0); start.vu0_acc = _mm_set_ps(flt(g), flt(g), flt(g), flt(g));
            start.lo = g.n(); start.hi = g.n(); start.lo1 = g.n(); start.hi1 = g.n();
            const uint32_t e = g.u(100); start.pc = e < 70 || h.entryCount == 1 ? h.start : e < 98 ? h.entries[g.u(h.entryCount)] : e < 99 ? h.start + (g.u((h.end - h.start) / 4) << 2) : 0x100000u;
            if (!mine.empty())
            {
                start = *mine[(r / 4) % mine.size()]; g_stack = uint32_t(start.r[29].m128i_u64[0]) & (kRam - 16);
                if (r % 4) for (int n = 1 + int(g.u(3)); n > 0; --n) { const uint32_t k2 = g.u(40); if (k2 < 28 && k2) start.r[k2] = q(g, reg(g)); else if (k2 >= 28) start.f[g.u(32)] = flt(g); }
            }
            const int checks = g.u(3) ? 1 + int(g.u(40)) : 1 + int(g.u(1500));
            for (int n = g.u(3) || (!mine.empty() && r % 4 == 0) ? 0 : 1 + int(g.u(200)); n > 0; --n) // such numbers in the memory the registers point to, and on the stack
            {
                const uint32_t b = uint32_t(start.r[1 + g.u(31)].m128i_u64[0]); if (b < 0x100000u || b >= kRam - 8192u) continue;
                const uint32_t a = b + g.u(g.u(2) ? 64 : 2048), v = uint32_t(reg(g)), size = 1u << g.u(3), at = a & ~(size - 1u);
                memcpy(g_mem[0] + at, &v, size); memcpy(g_mem[1] + at, &v, size);
            }
            std::vector<Ev> first;
            g_cut = false; g_began = GetTickCount64();
            for (int i = 0; i < 2; ++i)
            {
                memcpy(&c[i], &start, sizeof start); g_rng.s = fake; g_checks = checks; g_ev.clear();
                (i ? h.hot : h.before)(g_mem[i], &c[i], rt); if (!i) first.swap(g_ev);
            }
            g_began = 0;
            while (g_clearing) Sleep(1); // the watchdog may still be writing zeros
            if (g_cut) { memcpy(g_mem[0], g_master, kRam); memcpy(g_mem[1], g_master, kRam); pages(0, pg); pages(1, pg); ++cut; continue; }
            ++total; calls += first.size(); std::string why;
            for (size_t i = 0; i < first.size() || i < g_ev.size(); ++i)
                if (i >= first.size() || i >= g_ev.size() || !(first[i] == g_ev[i]))
                {
                    char t[300]; Ev z{'-', 0, 0, 0, 0}; const Ev &a = i < first.size() ? first[i] : z, &b = i < g_ev.size() ? g_ev[i] : z;
                    snprintf(t, sizeof t, "event %zu of %zu/%zu: %c %x %x %x %llx | %c %x %x %x %llx", i, first.size(), g_ev.size(), a.k, a.a, a.b, a.c, a.h, b.k, b.a, b.b, b.c, b.h); why = t; break;
                }
            if (why.empty() && hashCtx(&c[0]) != hashCtx(&c[1]))
            {
                const uint8_t *a = (uint8_t *)&c[0], *b = (uint8_t *)&c[1]; size_t o = 0; while (a[o] == b[o] || (o >= offsetof(R5900Context, branch_pc) && o < offsetof(R5900Context, branch_pc) + 4)) ++o;
                char t[200]; snprintf(t, sizeof t, "registers at end: offset %zu (r%zu / f%lld) pc %x %x", o, o / 16, (long long)(o - offsetof(R5900Context, f)) / 4, c[0].pc, c[1].pc); why = t;
            }
            for (int i = 0; i < 2; ++i)
            {
                const uint64_t n = pages(i, pg);
                for (uint64_t k2 = 0; k2 < n; ++k2)
                {
                    const size_t o = (uint8_t *)pg[k2] - g_mem[i];
                    if (why.empty() && memcmp(g_mem[0] + o, g_mem[1] + o, 4096)) { size_t x = 0; while (g_mem[0][o + x] == g_mem[1][o + x]) ++x; char t[100]; snprintf(t, sizeof t, "memory %zx", o + x); why = t; }
                    if (i || true) { if (i == 0 && why.empty()) continue; }
                }
                if (i == 1)
                {
                    // both back to the dump
                    for (uint64_t k2 = 0; k2 < n; ++k2) { const size_t o = (uint8_t *)pg[k2] - g_mem[1]; memcpy(g_mem[0] + o, g_master + o, 4096); memcpy(g_mem[1] + o, g_master + o, 4096); }
                }
                else { static std::vector<size_t> keep; keep.clear(); for (uint64_t k2 = 0; k2 < n; ++k2) keep.push_back((uint8_t *)pg[k2] - g_mem[0]);
                    const uint64_t m = pages(1, pg); std::vector<void *> other(pg.begin(), pg.begin() + m);
                    for (void *p : other) { const size_t o = (uint8_t *)p - g_mem[1]; if (why.empty() && memcmp(g_mem[0] + o, g_mem[1] + o, 4096)) { size_t x = 0; while (g_mem[0][o + x] == g_mem[1][o + x]) ++x; char t[100]; snprintf(t, sizeof t, "memory %zx", o + x); why = t; } }
                    for (size_t o : keep) { memcpy(g_mem[0] + o, g_master + o, 4096); memcpy(g_mem[1] + o, g_master + o, 4096); }
                    for (void *p : other) { const size_t o = (uint8_t *)p - g_mem[1]; memcpy(g_mem[0] + o, g_master + o, 4096); memcpy(g_mem[1] + o, g_master + o, 4096); }
                    pages(0, pg); pages(1, pg); break; }
            }
            if (!why.empty() && ++diff <= 2) printf("DIFF %s run %d start %x: %s\n", h.name, r, start.pc, why.c_str());
        }
        if (const char *p = getenv("HOTCOV")) if (FILE *q2 = fopen(p, "a")) { fprintf(q2, "%s %u ", h.name, h.blocks); for (uint32_t i = 1; i <= h.blocks; ++i) fputc('0' + g_hotCov[i], q2); fputc('\n', q2); fclose(q2); } // blocks reached
        uint32_t cov = 0; for (uint32_t i = 1; i <= h.blocks; ++i) cov += g_hotCov[i];
        allCov += cov; allBlocks += h.blocks; bad += diff != 0;
        printf("%s %s blocks %u/%u entries %u diff %d/%d\n", diff ? "BAD " : "same", h.name, cov, h.blocks, h.entryCount, diff, runs); fflush(stdout);
    }
    printf("TOTAL runs %d, endless ones cut %d, functions with differences %d, blocks reached %llu of %llu, events compared %llu\n", total, cut, bad, allCov, allBlocks, calls);
    return bad != 0;
}
