// Offline test of the translated sound driver and of the loop recognition in iop_emulator.cpp. Build and run: testbuild.py iop, iop/check.py. Usage:
//   iop <MODULES folder> <2 MB dump of IOP memory> <rounds>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <intrin.h>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#define private public
#include "emulator/iop_emulator.cpp"
#undef private
using namespace ps2x::iop;
using namespace ps2x::iop::detail;
struct Host : IopHost
{
    bool readGuest(uint32_t, void *, size_t) const override { return false; }
    bool writeGuest(uint32_t, const void *, size_t) override { return false; }
    bool zeroGuest(uint32_t, size_t) override { return false; }
    bool normalizeGuestAddress(uint32_t, uint32_t &) const override { return false; }
    uint32_t allocateIopHandle(IopHandleKind) override { return 0; }
    uint32_t allocateGuest(uint32_t, uint32_t) override { return 0; }
    void freeGuest(uint32_t) override {}
    void audioCommand(uint32_t, uint32_t, GuestBuffer, GuestBuffer) override {}
    std::string hostPath(HostPathKind) const override { return {}; }
    std::string translateGuestPath(std::string_view p) const override { return std::string(p); }
    uint64_t openHostFile(std::string_view) override { return 0; }
    bool hostFileSize(uint64_t, uint64_t &) const override { return false; }
    bool readHostFile(uint64_t, uint64_t, void *, size_t, size_t &) override { return false; }
    void closeHostFile(uint64_t) override {}
    int32_t memoryCard(const MemoryCardRequest &) override { return 0; }
    bool hasGuestFunction(uint32_t) const override { return false; }
    bool invokeGuestFunction(uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *) override { return false; }
    void log(LogLevel, std::string_view m) override { std::fprintf(stderr, "%.*s\n", (int)m.size(), m.data()); }
};
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 16); }
static std::vector<uint8_t> file(const std::string &p)
{
    std::vector<uint8_t> v;
    if (FILE *f = std::fopen(p.c_str(), "rb")) { std::fseek(f, 0, SEEK_END); v.resize(std::ftell(f)); std::fseek(f, 0, SEEK_SET); std::fread(v.data(), 1, v.size(), f); std::fclose(f); }
    if (v.empty()) { std::printf("cannot read %s\n", p.c_str()); std::exit(1); }
    return v;
}
int main(int argc, char **argv)
{
    if (argc < 4) return 1;
    Host host;
    auto dump = file(argv[2]);
    // 1. the emulator's own loader over the files of the disc
    static IopMemory mem;
    uint32_t cursor = kModuleLoadBase;
    size_t words = 0, bad = 0;
    std::vector<std::pair<uint32_t, uint32_t>> codeRanges;
    for (const char *n : {"SIO2MAN", "MCMAN", "MCSERV", "PADMAN", "IOPUTY", "FIO", "LIBSD", "SDRV_IOP"})
    {
        auto image = file(std::string(argv[1]) + "/" + n + ".IRX");
        const auto r = IopModuleLoader::load(image, mem, cursor);
        cursor = r.nextModuleCursor;
        std::printf("loader: %-8s base %05x size %05x entry %05x relocations %s\n", n, r.base, r.size, r.entry, r.relocationsComplete ? "ok" : "BAD");
    }
    // 2. every instruction word named in the translation: dump and loader
    auto impl = std::make_unique<IopEmulator::Impl>(host);
    IopEmulator::Impl &m = *impl;
    uint8_t *ram = m.memory.fastRamData(), *owned = m.memory.fastOwnedData();
    std::memcpy(ram, dump.data(), IopMemory::RamSize);
    IopCpuState z{};
    z.pc = 0x100000u;
    (void)m.fastBatchNew(z, 1u, 1); // sets the hooks and the table
    std::memcpy(ram, dump.data(), IopMemory::RamSize);
    for (uint32_t i = 0; i < iopaot::kEntryCount; ++i)
    {
        const uint32_t pc = iopaot::kEntries[i].pc;
        ++words;
        if (std::memcmp(mem.fastRamData() + pc, ram + pc, 4) != 0) { ++bad; std::printf("loader and dump differ at %05x\n", pc); }
    }
    std::printf("loader: first words of %zu entry points against the dump: %zu differ\n", words, bad);
    // 3. loop recognition: results of scanSkip and voiceSkip, also with single bits of the driver changed
    const uint32_t hooks[] = {0x82E4Cu, 0x82F14u, 0x8CB08u, 0x81880u, 0x818F8u, 0x81970u, 0x819B8u, 0x81A00u, 0x81A94u, 0x8A624u, 0x8A9B8u};
    uint64_t digest = 14695981039346656037ull;
    const auto mix = [&](const void *p, size_t n) { for (size_t i = 0; i < n; ++i) digest = (digest ^ ((const uint8_t *)p)[i]) * 1099511628211ull; };
    std::map<uint32_t, std::array<uint64_t, 3>> seen;
    const auto call = [&](uint32_t h, uint64_t s) -> uint64_t
    {
        const uint64_t keep = seed;
        seed = s;
        IopCpuState c{};
        for (int r = 1; r < 32; ++r) c.gpr[r] = (rnd() & 1u) ? rnd() % 24u : 0x120000u + (rnd() % 0xC0000u & ~3u);
        c.gpr[16] = h == 0x8A624u ? rnd() % 48u : h == 0x81A00u || h == 0x81A94u ? 0x120000u + rnd() % 0x10000u : rnd() % 128u;
        c.gpr[18] = rnd() % 24u;
        c.gpr[21] = rnd() % 16u;
        if (h == 0x8A9B8u) c.gpr[20] = 0u;
        if (h != 0x8A9B8u) { const uint32_t bit = 1u << (rnd() % 24u); for (int r = 17; r < 24; ++r) if (h < 0x82000u && r != 18 && (rnd() & 1u)) c.gpr[r] = bit; }
        c.pc = h;
        seed = keep;
        const bool scan = h == 0x82E4Cu || h == 0x82F14u || h == 0x8CB08u;
        const uint64_t k = scan ? m.scanSkip(c, ram, h, 4000u, 0u) : m.voiceSkip(c, ram, h, 4000u, 0u);
        mix(&k, 8); mix(c.gpr.data(), 128); mix(&c.pc, 4);
        return k;
    };
    for (const uint32_t h : hooks)
    {
        std::vector<uint64_t> good;
        for (int i = 0; i < 4000; ++i)
        {
            const uint64_t s = (uint64_t(rnd()) << 20) | 1u;
            ++seen[h][0];
            if (call(h, s) != 0u) { ++seen[h][1]; if (good.size() < 4u) good.push_back(s); }
        }
        // one bit changed in each word of the loop and of the routine it calls
        std::vector<uint32_t> places;
        for (uint32_t a = h; a < h + 0x1C0u; a += 4u) places.push_back(a);
        for (uint32_t a = h; a < h + 0x20u; a += 4u)
        {
            uint32_t w; std::memcpy(&w, ram + a, 4);
            if (w >> 26 == 3u) for (uint32_t t = (w & 0x3FFFFFFu) << 2, k = 0; k < 12u; ++k) places.push_back(t + 4u * k);
        }
        for (const uint32_t a : places)
            for (uint32_t bit = 0; bit < 32u; ++bit)
            {
                uint32_t w, x; std::memcpy(&w, ram + a, 4);
                x = w ^ (1u << bit);
                std::memcpy(ram + a, &x, 4);
                bool any = false;
                for (const uint64_t s : good) any = call(h, s) != 0u || any;
                std::memcpy(ram + a, &w, 4);
                if (!any) ++seen[h][2];
            }
        std::printf("recognition: %05x skips in %llu of %llu states; %llu changed bits refused\n", h, seen[h][1], seen[h][0], seen[h][2]);
    }
    std::printf("recognition: digest %016llx\n", digest);
    // 4. translated code against the old interpreter loop from the same state
    if (iopaot::kEntryCount == 0) return 0;
    const uint32_t lo = 0x45D00u, hi = 0x92100u;
    const int rounds = std::atoi(argv[3]);
    const bool detail = argc > 4;
    std::vector<uint8_t> own0(owned, owned + IopMemory::RamSize);
    uint64_t inCode0 = iopaot::g_inCode, changed = 0;
    for (int r = 0; r < rounds; ++r)
        for (uint32_t i = 0; i < iopaot::kEntryCount; ++i)
        {
            if (m.fast2Hooks.test(iopaot::kEntries[i].pc)) continue;
            IopCpuState c{};
            for (int g = 1; g < 32; ++g)
                switch (rnd() % 6u)
                {
                case 0: c.gpr[g] = rnd(); break;
                case 1: c.gpr[g] = rnd() % 200u; break;
                case 2: c.gpr[g] = 0x8FA70u + (rnd() % 0x2600u & ~3u); break;
                default: c.gpr[g] = 0x120000u + (rnd() % 0xC0000u & ~3u); break;
                }
            c.gpr[29] = 0x1E0000u + (rnd() % 0x4000u & ~7u);
            c.gpr[31] = (rnd() & 3u) ? iopaot::kEntries[rnd() % iopaot::kEntryCount].pc : kCallReturnSentinel;
            c.hi = rnd(); c.lo = rnd();
            c.cop0[12] = 0x401u;
            c.pc = iopaot::kEntries[i].pc | ((rnd() & 7u) == 0u ? 0x80000000u : 0u);
            const uint32_t at = lo + (rnd() % (hi - lo) & ~3u);
            const bool change = (rnd() & 15u) == 0u; // a changed instruction somewhere near
            if (change) { const uint32_t a = (iopaot::kEntries[i].pc + rnd() % 64u) & ~3u; ram[a + 1u] ^= uint8_t(1u << (rnd() & 7u)); ++changed; }
            (void)at;
            uint32_t stop = 0;
            const uint64_t limit = 1u + rnd() % 600u, badBefore = m.fast2Bad;
            const IopCpuState c0 = c;
            std::vector<uint8_t> keep;
            const bool look = detail && iopaot::kEntries[i].pc == std::strtoul(argv[4], nullptr, 16);
            if (look) keep.assign(ram, ram + IopMemory::RamSize);
            (void)m.fast2Check(c, ram, owned, limit, true, stop);
            if (m.fast2Bad != badBefore && look)
            {
                std::vector<uint8_t> oldRam(ram, ram + IopMemory::RamSize);
                std::memcpy(ram, keep.data(), IopMemory::RamSize);
                IopCpuState a = c0;
                size_t undo = 0;
                uint32_t st = 0;
                (void)iopaot::run<true>(a, ram, owned, limit, m.fast2Hooks, st, m.fast2Undo.data(), &undo);
                std::printf("changed instruction %d, limit %llu\n", change, limit);
                std::printf("pendingLoad %d/%d reg %u/%u value %08x/%08x branchPending %d/%d target %08x/%08x hi %08x/%08x lo %08x/%08x exception %d/%d yielded %d/%d\n", c.pendingLoad, a.pendingLoad,
                            c.pendingLoadReg, a.pendingLoadReg, c.pendingLoadValue, a.pendingLoadValue, c.branchPending, a.branchPending, c.branchTarget, a.branchTarget, c.hi, a.hi, c.lo, a.lo, c.exception, a.exception, c.yielded, a.yielded);
                for (uint32_t x = 0; x < IopMemory::RamSize; ++x)
                    if (oldRam[x] != ram[x]) std::printf("ram %06x interpreter %02x translated %02x\n", x, oldRam[x], ram[x]);
                std::memcpy(ram, keep.data(), IopMemory::RamSize);
                IopCpuState b = c0;
                for (uint64_t k = 0; k < limit; ++k)
                {
                    const uint32_t at = b.pc & 0x1FFFFFu;
                    if (std::memcmp(ram + at, keep.data() + at, 4) != 0) std::printf("instruction %llu at %06x was overwritten during the run: %08x -> %08x\n", k, at, *(uint32_t *)(keep.data() + at), *(uint32_t *)(ram + at));
                    if (m.fast2Old(b, ram, owned, 1u, true, st) == 0u) break;
                }
                for (uint32_t x = iopaot::kEntries[i].pc - 64u; x < iopaot::kEntries[i].pc + 192u; x += 4u)
                    if (std::memcmp(keep.data() + x, dump.data() + x, 4) != 0) std::printf("changed word at %06x: %08x -> %08x\n", x, *(uint32_t *)(dump.data() + x), *(uint32_t *)(keep.data() + x));
            }
            std::memcpy(ram + lo, dump.data() + lo, hi - lo);
            std::memcpy(owned + lo, own0.data() + lo, hi - lo);
            if ((i & 1023u) == 0u) { std::memcpy(ram, dump.data(), IopMemory::RamSize); std::memcpy(owned, own0.data(), IopMemory::RamSize); }
        }
    std::printf("translated against interpreter: %u entry points, %llu runs (%llu with a changed instruction), %llu instructions, %.1f%% in translated code, %llu mismatches\n",
                iopaot::kEntryCount, m.fast2Batches, changed, m.fast2Instructions,
                100.0 * double(iopaot::g_inCode - inCode0) / double(iopaot::g_inCode + iopaot::g_inInterpreter), m.fast2Bad);
    return m.fast2Bad || bad ? 1 : 0;
}
