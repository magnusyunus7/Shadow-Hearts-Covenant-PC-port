// Differential fuzzer for the VU1 core. Link it against two cores and compare
// the printed per-case hashes: every line must be identical.
//
// usage: fuzz.exe <seed> <cases>
// Each case: random valid microcode (16 KiB), random registers and VU data
// (including denormal / huge / Inf / NaN values), then execute() with a random
// cycle budget followed by resume() calls while the program has not ended.
// The hash covers every VU1State field (including cycles), all of VU1 data
// memory and every GIF packet produced by XGKICK.
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

bool g_vuTrace = false;
int g_vuTraceReg = 17, g_vuTraceLane = 1;

namespace
{
    struct Hasher
    {
        uint64_t h = 14695981039346656037ull;
        void bytes(const void *data, size_t size)
        {
            const auto *b = static_cast<const uint8_t *>(data);
            for (size_t i = 0; i < size; ++i)
            {
                h ^= b[i];
                h *= 1099511628211ull;
            }
        }
        template <class T>
        void value(const T &v) { bytes(&v, sizeof(v)); }
    };

    std::mt19937_64 rng;
    uint32_t rnd(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    uint32_t bits32() { return static_cast<uint32_t>(rng()); }

    float randomFloat()
    {
        uint32_t b = bits32();
        switch (rnd(12))
        {
        case 0: b &= 0x807FFFFFu; break;                                  // denormal / zero
        case 1: b = (b & 0x807FFFFFu) | 0x7F800000u; break;               // Inf / NaN
        case 2: b = (b & 0x807FFFFFu) | (0xFEu << 23); break;             // huge
        case 3: b = (b & 0x807FFFFFu) | ((1u + rnd(3)) << 23); break;     // tiny normal
        case 4: b = rnd(2) ? 0u : 0x80000000u; break;                     // +-0
        case 5: b = (b & 0x807FFFFFu) | ((126u + rnd(3)) << 23); break;   // ~1.0
        default: b = (b & 0x807FFFFFu) | ((100u + rnd(56)) << 23); break; // ordinary
        }
        float f;
        std::memcpy(&f, &b, sizeof(f));
        return f;
    }

    // Upper instruction: any defined FMAC/special op with random fields.
    uint32_t randomUpper()
    {
        static const uint8_t ops[] = {
            0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
            0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
            0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F};
        static const uint8_t specials[] = {
            0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
            0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
            0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2C, 0x2D, 0x2E, 0x2F};
        uint32_t fields = bits32() & 0x01FFFFC0u; // dest, ft, fs, fd
        static const bool fullOuterProduct = std::getenv("FUZZ_OPXYZ") != nullptr;
        // OPMULA/OPMSUB read fs.yzx and ft.zxy; with FUZZ_OPXYZ they use .xyz
        // like real programs do (the hazard table covers only those lanes).
        auto opDest = [&] { if (fullOuterProduct) fields = (fields & ~0x01E00000u) | (0xEu << 21); };
        if (rnd(10) < 3)
        {
            const uint8_t sp = specials[rnd(sizeof(specials))];
            if (sp == 0x2Eu)
                opDest();
            return (fields & ~0x7C0u) | (static_cast<uint32_t>(sp >> 2) << 6) | 0x3Cu | (sp & 3u);
        }
        const uint8_t op = ops[rnd(sizeof(ops))];
        if (op == 0x2Eu)
            opDest();
        return fields | op;
    }

    uint32_t randomLower()
    {
        const uint32_t fields = bits32() & 0x01FFFFFFu;
        switch (rnd(20))
        {
        case 0: case 1: return 0x8000033Cu; // NOP
        case 2: { static const uint8_t hi[] = {0x00, 0x01, 0x04, 0x05}; return (uint32_t(hi[rnd(4)]) << 25) | fields; }
        case 3: { static const uint8_t hi[] = {0x08, 0x09}; return (uint32_t(hi[rnd(2)]) << 25) | fields; }
        case 4: { static const uint8_t hi[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1A, 0x1B, 0x1C};
                  return (uint32_t(hi[rnd(sizeof(hi))]) << 25) | fields; }
        case 5:
        {
            // Short branches (forward/back a few pairs) so loops stay local.
            static const uint8_t hi[] = {0x20, 0x21, 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F};
            const uint32_t imm = static_cast<uint32_t>(static_cast<int32_t>(rnd(17)) - 8) & 0x7FFu;
            return (uint32_t(hi[rnd(sizeof(hi))]) << 25) | (fields & ~0x7FFu) | imm;
        }
        case 6: { static const uint8_t d[] = {0x30, 0x31, 0x32, 0x34, 0x35};
                  return 0x80000000u | (fields & ~0x3Fu) | d[rnd(sizeof(d))]; }
        default:
        {
            static const uint8_t sp[] = {0x30, 0x31, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D,
                                         0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x64, 0x68, 0x69, 0x6C, 0x70, 0x71,
                                         0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D};
            uint8_t special = sp[rnd(sizeof(sp))];
            if (special == 0x6C && rnd(4) != 0) // keep XGKICK rarer
                special = 0x30;
            return 0x80000000u | (fields & ~0x7C3u) | (static_cast<uint32_t>(special >> 2) << 6) | 0x3Cu | (special & 3u);
        }
        }
    }
}

int main(int argc, char **argv)
{
    const uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1;
    const uint32_t cases = argc > 2 ? static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 1000;
    rng.seed(seed);

    PS2Memory mem;
    if (!mem.initialize())
        return 4;
    GS gs;
    gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs());
    Hasher packets;
    mem.setGifPacketCallback([&](const uint8_t *data, uint32_t len)
    {
        packets.value(len);
        packets.bytes(data, len);
    });

    VU1Interpreter vu;
    uint8_t *code = mem.getVU1Code();
    uint8_t *data = mem.getVU1Data();
    uint64_t budgetStops = 0;
    for (uint32_t c = 0; c < cases; ++c)
    {
        // A third of the cases reuse the previous program with new data, as the game does.
        if (c == 0 || rnd(3) != 0)
        {
            for (uint32_t pc = 0; pc < PS2_VU1_CODE_SIZE; pc += 8)
            {
                uint32_t upper = randomUpper();
                uint32_t lower = randomLower();
                if (rnd(10) == 0)
                {
                    upper |= 0x80000000u; // I bit: lower is a float immediate
                    float f = randomFloat();
                    std::memcpy(&lower, &f, sizeof(lower));
                }
                if (rnd(120) == 0)
                    upper |= 0x40000000u; // E bit
                std::memcpy(code + pc, &lower, 4);
                std::memcpy(code + pc + 4, &upper, 4);
            }
            mem.markVU1CodeModified();
        }
        for (uint32_t i = 0; i < PS2_VU1_DATA_SIZE; i += 4)
        {
            uint32_t w;
            if (rnd(4) == 0)
                w = bits32() & 0x3FFu; // small integers (addresses, counts)
            else
            {
                float f = randomFloat();
                std::memcpy(&w, &f, sizeof(w));
            }
            // Word 0 of each qword may be read as a GIFtag by XGKICK: keep
            // NLOOP small with EOP set, so packets fit the PATH1 buffer
            // instead of aborting the program (an invalid-program error path).
            if ((i & 15u) == 0u)
                w = (w & ~0xFFFFu) | 0x8000u | rnd(16);
            std::memcpy(data + i, &w, 4);
        }

        VU1State &st = vu.state();
        if (rnd(4) == 0)
            vu.reset();
        for (int r = 1; r < 32; ++r)
            for (int l = 0; l < 4; ++l)
                st.vf[r][l] = randomFloat();
        for (int r = 1; r < 16; ++r)
            st.vi[r] = static_cast<int16_t>(rnd(2) ? rnd(64) : bits32());
        for (int l = 0; l < 4; ++l)
            st.acc[l] = randomFloat();
        st.q = randomFloat();
        st.p = randomFloat();
        st.i = randomFloat();
        st.mac = bits32() & 0xFFFFu;
        st.clip = bits32() & 0xFFFFFFu;
        st.status = bits32() & 0xFFFu;
        st.dBitEnabled = false;
        st.tBitEnabled = false;

        static const char *traceCase = std::getenv("FUZZ_TRACE");
        g_vuTrace = traceCase && std::strtoul(traceCase, nullptr, 10) == c;
        if (const char *r = std::getenv("FUZZ_REG")) { g_vuTraceReg = std::atoi(r); g_vuTraceLane = std::atoi(std::strchr(r, '.') + 1); }
        static const uint32_t budgets[] = {65536, 65536, 65536, 3, 7, 20, 61, 200, 1000};
        const uint32_t startPC = rnd(PS2_VU1_CODE_SIZE / 8) * 8;
        // FUZZ_EMIT=<file>: write every case's program for aot_gen (AOT1 records).
        if (static const char *emit = std::getenv("FUZZ_EMIT"); emit && emit[0])
        {
            static FILE *ef = std::fopen(emit, "ab");
            const uint32_t header[2] = {0x31544F41u, startPC};
            std::fwrite(header, sizeof(header), 1, ef);
            std::fwrite(code, 1, PS2_VU1_CODE_SIZE, ef);
            std::fflush(ef);
        }
        vu.execute(code, PS2_VU1_CODE_SIZE, data, PS2_VU1_DATA_SIZE, gs, &mem,
                   startPC, rnd(1024), rnd(1024), budgets[rnd(sizeof(budgets) / sizeof(budgets[0]))]);

        Hasher h;
        for (int step = 0;; ++step)
        {
            const VU1State &s = vu.state();
            h.bytes(s.vf, sizeof(s.vf));
            h.bytes(s.vi, sizeof(s.vi));
            h.bytes(s.acc, sizeof(s.acc));
            h.value(s.q); h.value(s.p); h.value(s.i); h.value(s.r);
            h.value(s.pc); h.value(s.mac); h.value(s.clip); h.value(s.status);
            h.value(s.cycles);
            h.value(s.ebit); h.value(s.haltAfterDelaySlot); h.value(s.stoppedByD); h.value(s.stoppedByT);
            h.value(s.branchPending); h.value(s.branchTarget); h.value(s.branchDelay);
            h.bytes(data, PS2_VU1_DATA_SIZE);
            static const char *dumpCase = std::getenv("FUZZ_DUMP");
            if (dumpCase && std::strtoul(dumpCase, nullptr, 10) == c)
            {
                std::printf("step %d pc=%x cycles=%llu mac=%x clip=%x status=%x q=%08x p=%08x ebit=%d br=%d/%x/%u halt=%d\n",
                            step, s.pc, static_cast<unsigned long long>(s.cycles), s.mac, s.clip, s.status,
                            std::bit_cast<uint32_t>(s.q), std::bit_cast<uint32_t>(s.p), s.ebit, s.branchPending,
                            s.branchTarget, s.branchDelay, s.haltAfterDelaySlot);
                for (int r = 0; r < 16; ++r)
                    std::printf(" vi%d=%d", r, s.vi[r]);
                std::printf("\n acc=%08x %08x %08x %08x\n", std::bit_cast<uint32_t>(s.acc[0]), std::bit_cast<uint32_t>(s.acc[1]),
                            std::bit_cast<uint32_t>(s.acc[2]), std::bit_cast<uint32_t>(s.acc[3]));
                for (int r = 0; r < 32; ++r)
                    std::printf(" vf%d=%08x %08x %08x %08x\n", r, std::bit_cast<uint32_t>(s.vf[r][0]), std::bit_cast<uint32_t>(s.vf[r][1]),
                                std::bit_cast<uint32_t>(s.vf[r][2]), std::bit_cast<uint32_t>(s.vf[r][3]));
                Hasher dh;
                dh.bytes(data, PS2_VU1_DATA_SIZE);
                std::printf(" data=%016llx\n", static_cast<unsigned long long>(dh.h));
            }
            // A program still running after its budget is resumed (MSCNT), up
            // to a few times, sometimes with a fresh random budget.
            const bool running = s.ebit || s.branchPending || s.haltAfterDelaySlot ||
                                 (s.cycles != 0 && step < 3 && rnd(2) == 0);
            if (step >= 3 || !running)
                break;
            ++budgetStops;
            vu.resume(code, PS2_VU1_CODE_SIZE, data, PS2_VU1_DATA_SIZE, gs, &mem,
                      rnd(1024), rnd(1024), budgets[3 + rnd(6)]);
        }
        std::printf("%u %016llx %016llx\n", c, static_cast<unsigned long long>(h.h),
                    static_cast<unsigned long long>(packets.h));
    }
    std::fprintf(stderr, "cases=%u resumes=%llu\n", cases, static_cast<unsigned long long>(budgetStops));
    std::fflush(nullptr);
    std::_Exit(0);
}
