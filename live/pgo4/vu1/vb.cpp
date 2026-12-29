// vb.exe <rounds> <gap ns> <runs per frame> <frame us> <captures...>: the VU1 helper threads offline. A producer (the MTVU worker's part) hands the
// recorded runs to vu1mt as the game does (memory by marked VIF writes of what differs), a front thread takes the packets in order.
// Prints cycles per run of each part and a hash of all packets, of the memory and the registers after every round.
#include VUCORE
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <fstream>
#include <deque>
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned long long ULONG64;
extern "C" { __declspec(dllimport) int __stdcall DuplicateHandle(void *, void *, void *, void **, unsigned long, int, unsigned long); __declspec(dllimport) void *__stdcall GetCurrentProcess(); __declspec(dllimport) void *__stdcall GetCurrentThread(); __declspec(dllimport) unsigned long __stdcall GetCurrentThreadId();
__declspec(dllimport) void *__stdcall OpenThread(unsigned long, int, unsigned long); __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *, unsigned long long *); __declspec(dllimport) int __stdcall TerminateProcess(void *, unsigned int); __declspec(dllimport) void __stdcall Sleep(unsigned long); }
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
static HANDLE g_h[8]; static std::atomic<int> g_hn{0};
void ps2x_mtvuHelperThread(const char *) { HANDLE h; DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, 0, 0, 2); g_h[g_hn++] = h; }
struct Item { void *slot; uint32_t bytes; };
static Item g_ring[4096]; static std::atomic<uint64_t> g_pub{0}, g_eat{0}; static uint64_t g_app = 0;
void ps2x_gsfrontPublish() { if (g_pub.load(std::memory_order_relaxed) != g_app) { g_pub.store(g_app); g_pub.notify_one(); } }
void ps2x_gsfrontAppendSlot(void *s) { while (g_app - g_eat.load() >= 4000u) { ps2x_gsfrontPublish(); _mm_pause(); } g_ring[g_app % 4096u] = {s, 0u}; ++g_app; }
bool ps2x_vu1parUsable(PS2Memory *) { return true; }
void ps2x_vu1parFeed(void *slot, void (*fn)(void *, const uint8_t *, uint32_t), void *user);
static uint64_t g_hash = 1469598103934665603ull, g_bytes = 0;
static uint64_t mix(uint64_t h, const uint8_t *p, size_t n) { for (; n >= 8; n -= 8, p += 8) { uint64_t v; std::memcpy(&v, p, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; } for (; n; --n) h = (h ^ *p++) * 1099511628211ull; return h; }
static std::atomic<bool> g_end{false};
static uint64_t cyc(HANDLE h) { ULONG64 c = 0; QueryThreadCycleTime(h, &c); return c; }
struct Capture { VU1State initial{}; std::vector<uint8_t> code, data; };
int main(int argc, char **argv)
{
    std::vector<Capture> R; const unsigned rounds = std::atoi(argv[1]); const double gap = std::atof(argv[2]); const unsigned perFrame = std::atoi(argv[3]); const double frameUs = std::atof(argv[4]);
    for (int a = 5; a < argc; ++a)
    {
        std::ifstream file(argv[a], std::ios::binary); uint32_t h[9];
        while (file.read(reinterpret_cast<char *>(h), sizeof(h)))
        {
            if (h[0] != 0x31435556u || h[5] != sizeof(VU1State)) { std::printf("bad header %x %u %zu\n", h[0], h[5], sizeof(VU1State)); return 1; }
            Capture c; c.code.resize(h[2]); c.data.resize(h[3]);
            file.read(reinterpret_cast<char *>(&c.initial), sizeof(VU1State)); file.seekg(sizeof(VU1State), std::ios::cur);
            file.read(reinterpret_cast<char *>(c.code.data()), h[2]); file.read(reinterpret_cast<char *>(c.data.data()), h[3]); file.seekg(h[4], std::ios::cur);
            if (!file) break;
            R.push_back(std::move(c));
        }
    }
    // As in the game: many runs of a program in a row. DRAWONLY=1 leaves out programs that never go to the helpers.
    std::stable_sort(R.begin(), R.end(), [](const Capture &a, const Capture &b) { return a.code < b.code; });
    const double frontNs = std::getenv("FRONT_NS") ? std::atof(std::getenv("FRONT_NS")) : 0.0;
    if (std::getenv("DRAWONLY")) std::erase_if(R, [](const Capture &c) { bool draw = false; for (uint32_t i = 0; i < vu1aot::g_programCount; ++i) { const vu1aot::Program &p = vu1aot::g_programs[i]; if (vu1mt::kindOf(p.key) != vu1mt::Kind::Draw || p.wordCount == 0 || p.entryPc != c.initial.pc) continue; uint32_t bad = 0; for (uint32_t k = 0; k < p.wordCount && !bad; ++k) { uint32_t w[2]; std::memcpy(w, c.code.data() + p.words[k].pairIndex * 8u, 8); bad = w[0] != p.words[k].lower || w[1] != p.words[k].upper; } draw |= !bad; } return !draw; });
    PS2Memory mem; if (!mem.initialize()) return 4;
    GS gs; gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs()); VU1Interpreter vu(VU1Interpreter::Unit::VU1);
    uint64_t serialBytes = 0; mem.setGifPacketCallback([&](const uint8_t *p, uint32_t n) { serialBytes += n; g_hash = mix(g_hash, p, n); });
    HANDLE fh = nullptr;
    std::thread front([&] {
        fh = OpenThread(0x40, 0, GetCurrentThreadId());
        for (uint64_t k = 0;;)
        {
            uint64_t e = g_pub.load();
            if (k == e) { if (g_end) return; g_pub.wait(e); continue; }
            for (; k < e; ++k) { ps2x_vu1parFeed(g_ring[k % 4096u].slot, [](void *, const uint8_t *p, uint32_t n) { g_hash = mix(g_hash, p, n); g_bytes += n; }, nullptr); if (frontNs > 0) { const auto e = std::chrono::steady_clock::now() + std::chrono::nanoseconds(int64_t(frontNs)); while (std::chrono::steady_clock::now() < e) _mm_pause(); } g_eat.store(k + 1u); }
        }
    });
    const auto now = [] { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
    uint64_t c0m = 0, c0f = 0, c0h = 0, deltaQ = 0; double t0 = 0, burst = 0; uint64_t runs = 0; uint8_t *data = mem.getVU1Data(); const std::vector<uint8_t> *code = nullptr;
    const auto settle = [&] { ps2x_vu1parDrain(); ps2x_gsfrontPublish(); while (g_eat.load() != g_app) _mm_pause(); };
    for (unsigned r = 0; r < rounds + 1u; ++r)
    {
        if (r == 1u) { settle(); c0m = cyc(GetCurrentThread()); c0f = cyc(fh); c0h = 0; for (int i = 0; i < g_hn; ++i) c0h += cyc(g_h[i]); t0 = now(); runs = 0; burst = 0; g_hash = 1469598103934665603ull; deltaQ = 0; }
        double frame = now();
        for (size_t i = 0; i < R.size(); ++i)
        {
            Capture &c = R[i];
            if (!code || *code != c.code) { settle(); std::memcpy(mem.getVU1Code(), c.code.data(), c.code.size()); mem.markVU1CodeModified(); code = &c.code; }
            if (c.data.size() == PS2_VU1_DATA_SIZE)
                for (uint32_t q = 0; q < 1024u;)
                {
                    if (std::memcmp(data + q * 16u, c.data.data() + q * 16u, 16u) == 0) { ++q; continue; }
                    uint32_t e = q + 1u; while (e < 1024u && std::memcmp(data + e * 16u, c.data.data() + e * 16u, 16u) != 0) ++e;
                    std::memcpy(data + q * 16u, c.data.data() + q * 16u, (e - q) * 16u);
                    if (g_ps2xVu1parPending != 0 || g_ps2xVu1parMark) ps2x_vu1parMarkVif(q, e - q, 1u, 1u);
                    deltaQ += e - q; q = e;
                }
            vu.state() = c.initial;
            vu.execute(mem.getVU1Code(), PS2_VU1_CODE_SIZE, data, PS2_VU1_DATA_SIZE, gs, &mem, c.initial.pc, c.initial.top, c.initial.itop, 65536);
            ++runs;
            if (gap > 0) { const double e = now() + gap; while (now() < e) _mm_pause(); }
            if (perFrame && runs % perFrame == 0) { settle(); burst += now() - frame; const double left = frameUs - (now() - frame) / 1000.0; if (left > 1000) Sleep(DWORD(left / 1000.0)); frame = now(); }
        }
        settle(); g_hash = mix(g_hash, data, PS2_VU1_DATA_SIZE); g_hash = mix(g_hash, reinterpret_cast<uint8_t *>(vu.state().vf), sizeof(vu.state().vf)); g_hash = mix(g_hash, reinterpret_cast<uint8_t *>(vu.state().vi), sizeof(vu.state().vi));
    }
    const double wall = now() - t0; const uint64_t m1 = cyc(GetCurrentThread()) - c0m, f1 = cyc(fh) - c0f; uint64_t h1 = 0; for (int i = 0; i < g_hn; ++i) h1 += cyc(g_h[i]); h1 -= c0h;
    std::printf("records %zu runs %llu | kcyc/run worker %.2f helpers %.2f front %.2f sum %.2f | wall us/run %.2f | qwords/run %.0f | bytes %llu serial %llu | hash %016llx\n", R.size(), (unsigned long long)runs, m1 / 1e3 / runs, h1 / 1e3 / runs, f1 / 1e3 / runs, (m1 + h1 + f1) / 1e3 / runs, (burst > 0 ? burst : wall) / 1e3 / runs, double(deltaQ) / runs, (unsigned long long)g_bytes, (unsigned long long)serialBytes, (unsigned long long)g_hash);
    std::fflush(stdout); g_end = true; g_pub.store(g_app + 0u); TerminateProcess(GetCurrentProcess(), 0);
}
