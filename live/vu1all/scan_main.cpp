// scan_main <new.bin> <cases> <seed> <captures...>: runs every AOT1 record's program on inputs taken from real VUC1
// captures (other programs' state and data), as they are and mutated; prints one hash per case. Run once with
// PS2X_VU1_AOT=0 (interpreter) and once without, and compare the lines. Coverage per program goes to stderr.
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <vector>
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
#ifdef NO_COV // an uninstrumented programs file (the game's own object)
unsigned char g_cov[1]; int g_covN = 0, g_covStart[1], g_covEnd[1];
#else
extern unsigned char g_cov[];
extern const int g_covN, g_covStart[], g_covEnd[];
#endif
namespace
{
struct Cap { VU1State st{}; std::vector<uint8_t> data; };
struct Prog { uint32_t entry; std::vector<uint8_t> code; };
struct Hasher { uint64_t h = 14695981039346656037ull;
    void bytes(const void *p, size_t n) { auto *b = static_cast<const uint8_t *>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } }
    template <class T> void value(const T &v) { bytes(&v, sizeof(v)); } };
std::mt19937_64 rng;
uint32_t rnd(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
float rf() { static const float s[] = {0.01f, 1.f, 10.f, 300.f, 4096.f, 1e6f}; return (float(rnd(20001)) - 10000.f) / 10000.f * s[rnd(6)]; }
}
int main(int argc, char **argv)
{
    std::vector<Prog> progs; std::vector<Cap> caps;
    { std::ifstream f(argv[1], std::ios::binary); uint32_t h[2];
      while (f.read(reinterpret_cast<char *>(h), 8)) { Prog p{h[1], std::vector<uint8_t>(0x4000)}; f.read(reinterpret_cast<char *>(p.code.data()), 0x4000); progs.push_back(std::move(p)); } }
    const uint32_t cases = std::strtoul(argv[2], nullptr, 10);
    for (int a = 4; a < argc; ++a)
    {
        std::ifstream f(argv[a], std::ios::binary); uint32_t h[9];
        while (f.read(reinterpret_cast<char *>(h), sizeof(h)))
        {
            if (h[0] != 0x31435556u || h[5] != sizeof(VU1State) || h[3] != 0x4000u) return 1;
            Cap c; c.data.resize(h[3]);
            f.read(reinterpret_cast<char *>(&c.st), sizeof(VU1State));
            f.seekg(sizeof(VU1State) + h[2], std::ios::cur);
            f.read(reinterpret_cast<char *>(c.data.data()), h[3]);
            f.seekg(h[4], std::ios::cur);
            caps.push_back(std::move(c));
        }
    }
    std::fprintf(stderr, "programs=%zu captures=%zu\n", progs.size(), caps.size());
    PS2Memory mem; if (!mem.initialize()) return 4;
    GS gs; gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs());
    Hasher packets; uint64_t packetBytes = 0;
    mem.setGifPacketCallback([&](const uint8_t *d, uint32_t n) { packets.value(n); packets.bytes(d, n); packetBytes += n; });
    for (size_t pi = 0; pi < progs.size(); ++pi)
    {
        VU1Interpreter vu;
        rng.seed(std::strtoull(argv[3], nullptr, 10) * 1000003u + pi);
        std::memcpy(mem.getVU1Code(), progs[pi].code.data(), 0x4000);
        mem.markVU1CodeModified();
        uint64_t totalCycles = 0, full = 0; double execNs = 0; const uint64_t pb0 = packetBytes;
        for (uint32_t k = 0; k < cases; ++k)
        {
            const Cap &c = caps[rnd(static_cast<uint32_t>(caps.size()))];
            vu.reset();
            VU1State &s = vu.state(); s = c.st; s.cycles = 0;
            s.ebit = s.haltAfterDelaySlot = s.stoppedByD = s.stoppedByT = s.branchPending = false; s.branchTarget = s.branchDelay = 0;
            uint8_t *d = mem.getVU1Data(); std::memcpy(d, c.data.data(), 0x4000);
            const uint32_t mode = rnd(8);
            if (mode == 1 || mode == 2 || mode == 6) // some data words moved, scaled, zeroed or made special
                for (uint32_t i = 0, n = mode == 1 ? 40u : 600u; i < n; ++i)
                {
                    const uint32_t at = rnd(0x1000) * 4; float f; std::memcpy(&f, d + at, 4);
                    switch (rnd(6)) { case 0: f = -f; break; case 1: f *= 1.f + rf() * 0.01f; break; case 2: f = rf(); break; case 3: f = 0.f; break;
                        case 4: f += rf(); break; default: { const uint32_t sp[] = {0x7F800000u, 0xFF800000u, 1u, 0x7FC00000u, 0x80000000u, 0x7F7FFFFFu}; std::memcpy(&f, &sp[rnd(6)], 4); } }
                    std::memcpy(d + at, &f, 4);
                }
            if (mode == 3) // all coordinates of one lane scaled (pushes vertices off screen: clipping)
            { const uint32_t lane = rnd(4); const float m = rf(); for (uint32_t i = lane * 4; i < 0x4000; i += 16) { float f; std::memcpy(&f, d + i, 4); if (f == f && f > -1e7f && f < 1e7f && (f > 1e-6f || f < -1e-6f)) f *= m; std::memcpy(d + i, &f, 4); } }
            if (mode == 4 || mode == 6) for (int r = 1; r < 32; ++r) if (rnd(3) == 0) for (float &f : s.vf[r]) f = rf();
            if (mode == 5) for (int r = 1; r < 16; ++r) if (rnd(3) == 0) s.vi[r] = static_cast<int16_t>(rnd(1024));
            if (mode == 7) { s.status = rnd(0x1000); s.mac = rnd(0x10000); s.clip = rnd(0x1000000); for (float &f : s.acc) f = rf(); s.q = rf(); s.p = rf(); }
            packets = {};
            const uint32_t budget = rnd(6) == 0 ? 1u + rnd(3000) : 20000u;
            const uint32_t top = rnd(4) == 0 ? rnd(1024) : c.st.top, itop = rnd(4) == 0 ? rnd(64) : c.st.itop;
            const auto t0 = std::chrono::steady_clock::now();
            vu.execute(mem.getVU1Code(), 0x4000, d, 0x4000, gs, &mem, progs[pi].entry, top, itop, budget);
            for (int step = 0; step < 2 && budget < 20000u; ++step)
                vu.resume(mem.getVU1Code(), 0x4000, d, 0x4000, gs, &mem, top, itop, 5000u);
            execNs += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
            const VU1State &r = vu.state(); Hasher h;
            h.bytes(r.vf, sizeof(r.vf)); h.bytes(r.vi, sizeof(r.vi)); h.bytes(r.acc, sizeof(r.acc));
            h.value(r.q); h.value(r.p); h.value(r.i); h.value(r.r); h.value(r.pc); h.value(r.mac); h.value(r.clip); h.value(r.status);
            h.value(r.cycles); h.value(r.ebit); h.value(r.haltAfterDelaySlot); h.value(r.branchPending); h.value(r.branchTarget); h.value(r.branchDelay);
            h.bytes(d, 0x4000);
            totalCycles += r.cycles; full += r.cycles >= 20000u;
            std::printf("%zu.%u m%u %llu %016llx %016llx\n", pi, k, mode, static_cast<unsigned long long>(r.cycles), static_cast<unsigned long long>(h.h), static_cast<unsigned long long>(packets.h));
        }
        int hit = 0, all = 0;
        if (static_cast<int>(pi) < g_covN) { all = g_covEnd[pi] - g_covStart[pi]; for (int i = g_covStart[pi]; i < g_covEnd[pi]; ++i) hit += g_cov[i]; }
        std::fprintf(stderr, "prog %zu entry %04x: avg cycles %llu, ran to the limit %llu of %u, GIF bytes %llu, blocks run %d of %d, %.1f us per run\n", pi, progs[pi].entry,
                     static_cast<unsigned long long>(totalCycles / cases), static_cast<unsigned long long>(full), cases, static_cast<unsigned long long>(packetBytes - pb0), hit, all, execNs / 1000.0 / cases);
    }
    std::fflush(nullptr); std::_Exit(0);
}
