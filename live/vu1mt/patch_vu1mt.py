# patch_vu1mt.py: copies of vu_core.cpp (claude-playlog), PS2_MEMORY.cpp (claude-dmarun) and
# ps2_vif1_interpreter.cpp (claude-vifimg) with VU1 drawing programs on helper threads
# (vu1mt_core.inc, vu1mt_api.inc; PS2X_VU1_PAR=0 = as before).
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent


def read(p):
    return Path(p).read_text(encoding='utf-8').replace('\r\n', '\n')


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


# ---- VU1 core
s = read(work / 'claude-playlog' / 'vu_core.cpp')
s = sub(s, '#include <vector>\n#include "vu1_aot_rt.h"\n', '''#include <vector>
#include <string>
#include <thread>
#include "vu1_aot_rt.h"

// claude-vu1mt
void ps2x_mtvuHelperThread(const char *name); // PS2_MEMORY.cpp
void ps2x_gsfrontPublish();
void ps2x_gsfrontAppendSlot(void *slot);
bool ps2x_vu1parUsable(PS2Memory *memory);
int g_ps2xVu1parPending = 0; // MTVU worker only: 1 while slots are not committed
int g_ps2xVu1parMark = 0;    // check mode: note what VIF writes at any time
''')
s = sub(s, 'constexpr size_t kCommitGateSlots = 4;', 'constexpr size_t kCommitGateSlots = 16; // claude-vu1mt: helpers have one each')
s = sub(s, '        std::array<int16_t, 0x4000u / 8u> aotIndex{};\n    };\n',
        '        std::array<int16_t, 0x4000u / 8u> aotIndex{};\n        bool schedClean = false; // claude-vu1reset, per interpreter (claude-vu1mt)\n    };\n')
s = sub(s, '    std::atomic<const void *> g_schedClean{nullptr};\n', '')
s = sub(s, 'bool skip = lazy && g_schedClean.load(std::memory_order_relaxed) == this;', 'bool skip = lazy && commitGateFor(this).schedClean;')
s = sub(s, '''                snapshot(g_schedSnapshot);
            g_schedClean.store(this, std::memory_order_relaxed);''', '''                snapshot(g_schedSnapshot);
            CommitGate &gate = commitGateFor(this);
            gate.schedClean = &gate != &g_commitGateOverflow;''')
s = sub(s, '''m_unit == Unit::VU1 && g_schedClean.load(std::memory_order_relaxed) == this;
    if (schedCleanAtStart)
        g_schedClean.store(nullptr, std::memory_order_relaxed);''', '''m_unit == Unit::VU1 && t_runningGate->schedClean;
    if (schedCleanAtStart)
        t_runningGate->schedClean = false;''')
s = sub(s, '        g_schedClean.store(this, std::memory_order_relaxed);\n    m_state.cycles', '        gate.schedClean = true;\n    m_state.cycles')
assert 'g_schedClean' not in s
s = sub(s, '\nVU1Interpreter::VU1Interpreter(Unit unit)\n', '\n' + read(here / 'vu1mt_core.inc') + '\nVU1Interpreter::VU1Interpreter(Unit unit)\n')
s = sub(s, '''    if (!m_xgkick.active)
        return;

    static const bool captureEnabled''', '''    if (!m_xgkick.active)
        return;

    if (vu1mt::t_sink) // claude-vu1mt: kept for the GS front thread
    {
        vu1mt::Sink &sink = *vu1mt::t_sink;
        if (m_xgkick.totalBytes >= 16u) // as submitGifPacket
        {
            sink.bytes.insert(sink.bytes.end(), m_xgkick.packet.data(), m_xgkick.packet.data() + m_xgkick.totalBytes);
            sink.sizes.push_back(m_xgkick.totalBytes);
        }
        m_xgkick.active = false;
        return;
    }
    if (vu1mt::t_tee && m_xgkick.totalBytes >= 16u)
    {
        vu1mt::Sink &sink = *vu1mt::t_tee;
        sink.bytes.insert(sink.bytes.end(), m_xgkick.packet.data(), m_xgkick.packet.data() + m_xgkick.totalBytes);
        sink.sizes.push_back(m_xgkick.totalBytes);
    }

    static const bool captureEnabled''')
s = sub(s, '    ++g_ps2xStatXgkicks;\n', '    if (!vu1mt::t_sink)\n        ++g_ps2xStatXgkicks;\n')
s = sub(s, '''                             uint32_t maxCycles)
{
    resetScheduler();
''', '''                             uint32_t maxCycles)
{
    bool vu1parSetup = false; // claude-vu1mt
    vu1mt::SerialCheck vu1parCheck;
    if (m_unit == Unit::VU1 && memory && !vu1mt::t_inside && vu1mt::mode() != 0)
    {
        static const bool captureOn = vu1CaptureEnabled();
        static const bool verify = vu1AotVerifyPath() != nullptr;
        const vu1aot::Program *prog = nullptr;
        if (!verify && vuCode == memory->getVU1Code() && codeSize == PS2_VU1_CODE_SIZE && dataSize == PS2_VU1_DATA_SIZE &&
            !m_state.dBitEnabled && !m_state.tBitEnabled && vu1AotEnabled() && vu1FastEnabled() &&
            !(captureOn && (!vu1SampleKeyMode() || vu1Capture().active)))
            prog = aotLookup(commitGateFor(this), vuCode, memory->getVU1CodeGeneration(), startPC & microAddressMask());
        const vu1mt::Kind kind = prog ? vu1mt::kindOf(prog->key) : vu1mt::Kind::Serial;
        const bool usable = kind == vu1mt::Kind::Draw && ps2x_vu1parUsable(memory);
        if (usable)
        {
            vu1mt::dispatch(this, vuCode, vuData, gs, memory, startPC, top, itop, maxCycles,
                            static_cast<int32_t>(prog - vu1aot::g_programs));
            return;
        }
        if (kind == vu1mt::Kind::Draw && vu1mt::g)
            ++vu1mt::g->refused;
        if (g_ps2xVu1parPending != 0)
        {
            if (kind == vu1mt::Kind::Setup)
                vu1parSetup = true;
            else
                vu1mt::drain();
        }
        if (vu1mt::mode() == 2 && vu1mt::g && vu1mt::g->truthOn && !vu1parSetup)
        {
            vu1parCheck.begin();
            vu1parCheck.pc = startPC;
            vu1mt::g->truth->execute(vuCode, codeSize, vu1mt::g->truthMem.data(), dataSize, gs, memory, startPC, top, itop, maxCycles);
            vu1parCheck.main();
        }
    }
    resetScheduler();
''')
s = sub(s, 'if (m_unit == Unit::VU1 && memory && !t_kickDiscard && vu1AotVerifyActive()', 'if (m_unit == Unit::VU1 && memory && !vu1mt::t_inside && !t_kickDiscard && vu1AotVerifyActive()')
s = sub(s, '''    return;
    }
    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
}
''', '''    return;
    }
    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
    if (vu1parSetup) // claude-vu1mt
        vu1mt::setupRan(vuCode, gs, memory, startPC, top, itop, maxCycles);
}
''')
s = sub(s, '''                            uint32_t top, uint32_t itop, uint32_t maxCycles)
{
    m_state.top = top;''', '''                            uint32_t top, uint32_t itop, uint32_t maxCycles)
{
    if (m_unit == Unit::VU1 && !vu1mt::t_inside && g_ps2xVu1parPending != 0) // claude-vu1mt
        vu1mt::drain();
    vu1mt::SerialCheck vu1parCheck;
    if (m_unit == Unit::VU1 && !vu1mt::t_inside && vu1mt::mode() == 2 && vu1mt::g && vu1mt::g->truthOn)
    {
        vu1parCheck.begin();
        vu1parCheck.pc = m_state.pc;
        vu1mt::g->truth->resume(vuCode, codeSize, vu1mt::g->truthMem.data(), dataSize, gs, memory, top, itop, maxCycles);
        vu1parCheck.main();
    }
    m_state.top = top;''')
s = sub(s, '''    static const bool captureEnabled = vu1CaptureEnabled();
    if (captureEnabled && m_unit == Unit::VU1)
    {
        auto &capture''', '''    static const bool captureEnabled = vu1CaptureEnabled();
    if (captureEnabled && m_unit == Unit::VU1 && !vu1mt::t_inside)
    {
        auto &capture''')
s = sub(s, '''    if (isVu1)
    {
        // Every 10 s: how long''', '''    if (isVu1 && vu1mt::t_inside) // claude-vu1mt: added to the worker's numbers when committed
        vu1mt::t_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - runStart).count();
    else if (isVu1)
    {
        // Every 10 s: how long''')
s += '\n' + read(here / 'vu1mt_api.inc')
(here / 'vu_core.cpp').write_text(s, encoding='utf-8')

# ---- GS front thread, MTVU worker
s = read(work / 'claude-dmarun' / 'PS2_MEMORY.cpp')
s = sub(s, '    class GsFront\n    {\n', '''}
// claude-vu1mt (vu_core.cpp)
extern int g_ps2xVu1parPending;
void ps2x_vu1parDrain();
void ps2x_vu1parFeed(void *slot, void (*fn)(void *, const uint8_t *, uint32_t), void *user);
namespace
{
    class GsFront
    {
''')
s = sub(s, '            GsWriteReg,\n        };\n\n        static GsFront &get()', '            GsWriteReg,\n            Vu1Slot, // claude-vu1mt: the packets of a VU1 run on a helper thread\n        };\n\n        static GsFront &get()')
s = sub(s, 'if (kind != Packet || m_stage.size() >= kPublishBytes)', 'if ((kind != Packet && kind != Vu1Slot) || m_stage.size() >= kPublishBytes)')
s = sub(s, '''                m_packetBytes += h.size;
                break;
''', '''                m_packetBytes += h.size;
                break;
            case Vu1Slot:
                ps2x_vu1parFeed(reinterpret_cast<void *>(static_cast<uintptr_t>(h.a)), m_packetFn, m_packetUser);
                ++m_packets;
                break;
''')
s = sub(s, '''            if (t_mtvuWorker)
                GsFront::get().publish(); // before''', '''            if (g_ps2xVu1parPending != 0)
                ps2x_vu1parDrain();
            if (t_mtvuWorker)
                GsFront::get().publish(); // before''')
s = sub(s, '''void ps2x_mtvuSync(int reason)
{''', '''// ---- claude-vu1mt
void ps2x_mtvuHelperThread(const char *name)
{
    t_mtvuWorker = true; // as on the GS front thread: never syncs, never hands work over
    t_gsFrontThread = true;
    ThreadNaming::SetCurrentThreadName(name);
    static char names[8][16];
    static std::atomic<uint32_t> count{0};
    const uint32_t i = count.fetch_add(1u) & 7u;
    std::snprintf(names[i], sizeof(names[i]), "%s", name);
    ps2x_prof::registerCurrentThread(names[i]);
}

void ps2x_gsfrontPublish()
{
    GsFront::get().publish();
}

void ps2x_gsfrontAppendSlot(void *slot)
{
    GsFront::get().append(GsFront::Vu1Slot, 0u, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot)), 0u, nullptr);
}

bool ps2x_vu1parUsable(PS2Memory *memory)
{
    return GsFront::get().usable() && memory->m_gifArbiter && memory->m_gifArbiter->empty();
}

void ps2x_mtvuSync(int reason)
{''')
(here / 'PS2_MEMORY.cpp').write_text(s, encoding='utf-8')

# ---- VIF1
s = read(work / 'claude-vifimg' / 'ps2_vif1_interpreter.cpp')
s = sub(s, '#include "runtime/ps2_memory.h"\n', '''#include "runtime/ps2_memory.h"
// claude-vu1mt (vu_core.cpp)
extern int g_ps2xVu1parPending, g_ps2xVu1parMark;
void ps2x_vu1parDrain();
void ps2x_vu1parMarkVif(uint32_t addr, uint32_t count, uint32_t cl, uint32_t wl);
void ps2x_vu1parNoteMasked();
''')
s = sub(s, '                if (pos + copyBytes <= sizeBytes)\n                {\n                    std::memcpy(m_vu1Code', '''                if (pos + copyBytes <= sizeBytes)
                {
                    if (g_ps2xVu1parPending != 0) // claude-vu1mt: helpers may be running this code
                        ps2x_vu1parDrain();
                    std::memcpy(m_vu1Code''')
s = sub(s, '''            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)
            {
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
''', '''            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)
            {
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                if ((g_ps2xVu1parPending | g_ps2xVu1parMark) != 0) // claude-vu1mt
                {
                    // Write-protected lanes keep what a program may still have to write there.
                    if (maskEnable && (vif1_regs.mask & (vif1_regs.mask >> 1) & 0x55555555u) != 0u)
                    {
                        ps2x_vu1parNoteMasked();
                        ps2x_vu1parDrain();
                    }
                    else
                        ps2x_vu1parMarkVif(vuAddr, writeVectorCount, cl, wl);
                }
''')
(here / 'ps2_vif1_interpreter.cpp').write_text(s, encoding='utf-8')
