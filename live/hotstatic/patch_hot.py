# patch_hot.py: switches read on hot paths without a thread-safe-init check per call (claude-hotstatic).
#
# MSVC guards every function-local `static const x = f();` with a thread-safe-init check (a TLS read
# and a compare) on each pass, and a function that only returns such a static is often not inlined.
# Several of those sat on per-call paths: the guest-call dispatcher (zone log, battle-exit capture,
# replay, Graveyard return fix, the live probe's file path), eeCheckpointDue (every backward branch
# in the game code), and in the IOP: runEeCycles (every EE checkpoint), runCycles, the scan / voice
# loop skips (every hook hit) and the import-name compare.
#
# Each one now goes through hotCache<Read>(): the first call runs the old function (so the same
# environment variable is read at the same moment as before) and keeps its value in a plain global;
# later calls read the global. PS2X_HOT_STATICS=0: nothing is kept, every call runs the old function.
# The live probe: the dispatcher skips live_probe::tick() when tick would return at once (no probe
# file, or the same frame and not the 4096th call); otherwise tick runs as before.
#
# Writes this folder's ps2_runtime_fusion.cpp (from claude-onelookup's) and src/ (from
# claude-spu2silent's IOP sources; only iop_emulator.cpp changes).
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent

CACHE = '''
// claude-hotstatic: see patch_hot.py. hotCache<Read>() = Read(), kept after the first call.
namespace
{
const bool g_hotStaticsOn = []
{
    const char *v = std::getenv("PS2X_HOT_STATICS");
    const bool on = !(v && v[0] == '0');
    std::fprintf(stderr, "[hotstatic] %s switches read once and kept (PS2X_HOT_STATICS=%d)%s\\n", TU_NAME,
                 on ? 1 : 0, on ? "" : ": every call reads them as before");
    return on;
}();
template <typename T, T (*Read)()>
struct HotCacheSlot
{
    static inline T value{};
    static inline std::atomic<bool> ready{false};
};
template <typename T, T (*Read)()>
inline T hotCache()
{
    using Slot = HotCacheSlot<T, Read>;
    if (Slot::ready.load(std::memory_order_acquire))
        return Slot::value;
    const T v = Read();
    if (g_hotStaticsOn)
    {
        Slot::value = v;
        Slot::ready.store(true, std::memory_order_release);
    }
    return v;
}
} // namespace
'''


def patcher(text):
    state = {'s': text}

    def sub(old, new, count=1):
        s = state['s']
        assert s.count(old) == count, (old[:80], s.count(old))
        state['s'] = s.replace(old, new)
    return state, sub


# ---- runtime (dispatcher) ----
st, sub = patcher((work / 'claude-onelookup' / 'ps2_runtime_fusion.cpp').read_text(encoding='utf-8'))
assert 'claude-hotstatic' not in st['s']
shutil.copyfile(work / 'claude-onelookup' / 'live_probe.h', here / 'live_probe.h')

sub('''bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram,''', '#define TU_NAME "runtime:"' + CACHE + '''#undef TU_NAME
bool hotZoneLogRead() { return zoneLogOn(); }
bool hotBattleExitRead() { return battleExitCapturePath() != nullptr; }
bool hotReplayRead() { return gargoyleReplayPath() || fusionReplayPath(); }
bool hotGyReturnFixRead() { return gyReturnFixOn(); }
bool hotProbeFileRead() { return live_probe::filePath() != nullptr; }

bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram,''')

sub('''    g_shcRdram = rdram;
    static const bool zoneLog = zoneLogOn();''', '''    g_shcRdram = rdram;
    const bool zoneLog = hotCache<bool, hotZoneLogRead>(); // claude-hotstatic''')
sub('''    live_probe::tick(rdram, g_ps2xFrameNo);
    const bool probeWatch''', '''    // claude-hotstatic: tick() returns at once without a probe file, and on the same frame for all but
    // every 4096th call (counted in g_tickCalls); skip the call in exactly those cases.
    if (!g_hotStaticsOn)
        live_probe::tick(rdram, g_ps2xFrameNo);
    else if (hotCache<bool, hotProbeFileRead>())
    {
        const uint32_t frame = g_ps2xFrameNo;
        if (frame == live_probe::g_lastCheckFrame && ((live_probe::g_tickCalls + 1u) & 0xFFFu) != 0u)
            ++live_probe::g_tickCalls;
        else
            live_probe::tick(rdram, frame);
    }
    const bool probeWatch''')
sub('''    static const bool captureBattleExit = battleExitCapturePath() != nullptr;
    if (captureBattleExit && rdram &&''', '''    const bool captureBattleExit = hotCache<bool, hotBattleExitRead>(); // claude-hotstatic
    if (captureBattleExit && rdram &&''')
sub('''    // this charge bounds straight-line call chains that have no local loop.
    static const bool replay = gargoyleReplayPath() || fusionReplayPath();''', '''    // this charge bounds straight-line call chains that have no local loop.
    const bool replay = hotCache<bool, hotReplayRead>(); // claude-hotstatic''')
sub('''    if (rdram && ctx->pc == fallthroughPc && gyReturnFixOn())''',
    '''    if (rdram && ctx->pc == fallthroughPc && hotCache<bool, hotGyReturnFixRead>()) // claude-hotstatic''')
sub('''bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    static const bool replay = gargoyleReplayPath() || fusionReplayPath();''', '''bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    const bool replay = hotCache<bool, hotReplayRead>(); // claude-hotstatic''')
s = st['s']
assert '#include <atomic>' in s or '<atomic>' in s, 'atomic header'
(here / 'ps2_runtime_fusion.cpp').write_text(s, encoding='utf-8')
print('wrote', here / 'ps2_runtime_fusion.cpp')

# ---- IOP ----
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-spu2silent' / 'src', src)
f = src / 'emulator' / 'iop_emulator.cpp'
st, sub = patcher(f.read_text(encoding='utf-8'))
assert 'claude-hotstatic' not in st['s']

# The cache goes inside ps2x::iop::detail's anonymous namespace, after retMode(), before iequals.
sub('''        uint64_t g_retNameChecks = 0, g_retNameBad = 0;
''', '''        uint64_t g_retNameChecks = 0, g_retNameBad = 0;
#define TU_NAME "iop:"''' + CACHE.replace('namespace\n{\n', '').replace('} // namespace\n', '') + '''#undef TU_NAME
        bool idleSkipRead()
        {
            static const bool idleSkip = []
            {
                const char *v = std::getenv("PS2X_IOP_IDLE_SKIP");
                return !(v && v[0] == '0');
            }();
            return idleSkip;
        }
''')
sub('#include <intrin.h>\n', '#include <intrin.h>\n#include <atomic> // claude-hotstatic\n')
sub('''            const int mode = retMode();
            if (mode == 0)
                return iequalsOld(lhs, rhs);''', '''            const int mode = hotCache<int, retMode>(); // claude-hotstatic
            if (mode == 0)
                return iequalsOld(lhs, rhs);''')
sub('''            const int mode = scanMode();
            if (mode == 0)
                return 0;''', '''            const int mode = hotCache<int, scanMode>(); // claude-hotstatic
            if (mode == 0)
                return 0;''')
sub('''            const int mode = voiceMode();
            if (mode == 0 || cpu.branchPending || cpu.pendingLoad)''', '''            const int mode = hotCache<int, voiceMode>(); // claude-hotstatic
            if (mode == 0 || cpu.branchPending || cpu.pendingLoad)''')
sub('''                static const bool idleSkip = []
                {
                    const char *v = std::getenv("PS2X_IOP_IDLE_SKIP");
                    return !(v && v[0] == '0');
                }();''', '''                const bool idleSkip = hotCache<bool, idleSkipRead>(); // claude-hotstatic''')
sub('''        static const bool spu2Lite = []
        {
            const char *v = std::getenv("PS2X_SPU2_LOCK_SKIP");
            return !(v && v[0] == '0');
        }();''', '''        const bool spu2Lite = hotCache<bool, spu2LiteRead>(); // claude-hotstatic''')
sub('''        static const uint64_t quantum = []
        {
            const char *v = std::getenv("PS2X_IOP_SYNC");
            if (v && *v)
            {
                const unsigned long long n = std::strtoull(v, nullptr, 0);
                return static_cast<uint64_t>(n == 0ull ? 1ull : n);
            }
            return static_cast<uint64_t>(1u);
        }();''', '''        const uint64_t quantum = hotCache<uint64_t, iopSyncQuantumRead>(); // claude-hotstatic''')
# The three read functions: the old lambdas, unchanged, behind function-local statics as before.
sub('''    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)''', '''    // claude-hotstatic: the old switch reads, unchanged (hotCache keeps their first value).
    bool spu2LiteRead()
    {
        static const bool spu2Lite = []
        {
            const char *v = std::getenv("PS2X_SPU2_LOCK_SKIP");
            return !(v && v[0] == '0');
        }();
        return spu2Lite;
    }
    uint64_t iopSyncQuantumRead()
    {
        static const uint64_t quantum = []
        {
            const char *v = std::getenv("PS2X_IOP_SYNC");
            if (v && *v)
            {
                const unsigned long long n = std::strtoull(v, nullptr, 0);
                return static_cast<uint64_t>(n == 0ull ? 1ull : n);
            }
            return static_cast<uint64_t>(1u);
        }();
        return quantum;
    }

    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)''')
f.write_text(st['s'], encoding='utf-8')
print('wrote', f)
