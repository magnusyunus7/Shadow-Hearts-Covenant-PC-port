# patch_batch.py: silent SPU2 voices step once per mix call instead of once per output sample
# (claude-spu2batch). Writes this folder's src/ from claude-spu2ref's IOP sources; only iop_spu2.h
# changes (rebuild both iop_emulator.obj and iop_memory.obj).
#
# render() mixes ~2.4 output samples per call and, for every sample, walks the 48 voices: a Silent
# voice (envelope at 0, still walking its sample blocks for the loop and end flags) is stepped by one
# sample (stepSilentFast, claude-spu2silent), the others are mixed. Most started voices of a scene are
# Silent, so most of the work was those per-sample steps.
#
# A Silent voice stays Silent for the whole call (only a key-on, a register write between calls,
# changes that), and its stepping touches only its own counter/position/loop address and its own
# ENDX bit (nothing in the call reads them; SPU2 RAM is not written during a mix). Stepping it by n
# samples at once (counter += n * step, then the same block walk) ends in the same state as n single
# steps, because the walk over k positions is the same as k walks of one. So render() now first steps
# every voice that is Silent at the start of the call by all the call's samples, and the per-sample
# loop walks the voices that are sounding at the start (lowest first, as before). A voice that turns
# Silent during the call is stepped per sample from then on, as before.
#
# Only with claude-spu2silent's default (PS2X_SPU2_SILENT=1). PS2X_SPU2_BATCH=0: per-sample steps
# (spu2ref). =2: check mode: each batched step is also done per sample on a copy and compared
# ("[spu2-batch] check ...").
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-spu2ref' / 'src', src)
f = src / 'emulator' / 'core' / 'iop_spu2.h'
s = f.read_text(encoding='utf-8')
assert 'claude-spu2batch' not in s


def sub(old, new):
    global s
    assert s.count(old) == 1, old[:80]
    s = s.replace(old, new)


sub('''            const int32_t core0R = volume(m_regs[0x762u / 2u]);
            for (uint32_t f = 0; f < frames; ++f)''', '''            const int32_t core0R = volume(m_regs[0x762u / 2u]);
            // claude-spu2batch: voices Silent at the start step all frames now; the loop below walks
            // the others (see patch_batch.py).
            uint32_t walk[2] = {(1u << VoicesPerCore) - 1u, (1u << VoicesPerCore) - 1u};
            if (s_batchMode != 0 && s_silentMode == 1 && frames != 0u)
                batchSilent(frames, walk);
            for (uint32_t f = 0; f < frames; ++f)''')
sub('''                    Core &core = m_cores[c];
                    for (uint32_t i = 0; i < VoicesPerCore; ++i)
                    {
                        Voice &v = core.voices[i];
                        if (v.phase == Phase::Off)
                            continue;''', '''                    Core &core = m_cores[c];
                    for (uint32_t bits = walk[c]; bits != 0u; bits &= bits - 1u) // claude-spu2batch
                    {
                        const uint32_t i = static_cast<uint32_t>(_tzcnt_u32(bits));
                        Voice &v = core.voices[i];
                        if (v.phase == Phase::Off)
                            continue;''')
sub('''        static inline const int s_silentMode = silentMode();''', '''        static inline const int s_silentMode = silentMode();
        // claude-spu2batch: see patch_batch.py.
        static int batchMode()
        {
            const char *e = std::getenv("PS2X_SPU2_BATCH");
            const int m = !e || !e[0] ? 1 : (e[0] == '0' ? 0 : (e[0] == '2' ? 2 : 1));
            std::fprintf(stderr, "[spu2-batch] silent voices step once per mix call: %s (PS2X_SPU2_BATCH=%d)@@NL@@",
                         m == 0 ? "off, once per sample" : (m == 2 ? "on, checked per sample" : "on"), m);
            return m;
        }
        static inline const int s_batchMode = batchMode();
        uint64_t m_batchChecks = 0u, m_batchBad = 0u;
        // n single steps of a silent voice in one go: the counter takes all n steps, then the walk.
        void stepSilentFastN(uint32_t &endx, Voice &v, uint32_t voiceIndex, uint32_t n)
        {
            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu) * n;
            if (v.counter < 0x1000u)
                return;
            uint32_t k = v.counter >> 12;
            v.counter &= 0xFFFu;
            const uint32_t d = v.decodedIndex;
            const uint32_t first = d >= 27u ? 1u : 28u - d;
            if (k < first)
            {
                v.decodedIndex = d + k;
                return;
            }
            k -= first;
            for (;;)
            {
                const uint32_t base = v.addr & (RamWords - 1u) & ~7u;
                const uint32_t flags = (m_ram[base] >> 8) & 0xFFu;
                if ((flags & 0x4u) && !v.lsaWritten)
                    v.lsa = base;
                if (flags & 0x1u)
                {
                    endx |= 1u << voiceIndex;
                    v.addr = v.lsa;
                }
                else
                {
                    v.addr = (base + 8u) & (RamWords - 1u);
                }
                if (k < 28u)
                {
                    v.decodedIndex = k;
                    return;
                }
                k -= 28u;
            }
        }
        void batchSilent(uint32_t frames, uint32_t walk[2])
        {
            for (uint32_t c = 0; c < 2u; ++c)
            {
                Core &core = m_cores[c];
                uint32_t keep = 0u;
                for (uint32_t i = 0; i < VoicesPerCore; ++i)
                {
                    Voice &v = core.voices[i];
                    if (v.phase == Phase::Off)
                        continue;
                    if (v.phase != Phase::Silent)
                    {
                        keep |= 1u << i;
                        continue;
                    }
                    if (s_batchMode == 2)
                    {
                        Voice a = v;
                        uint32_t endxA = core.endx;
                        for (uint32_t f = 0; f < frames; ++f)
                            stepSilentFast(endxA, a, i);
                        stepSilentFastN(core.endx, v, i, frames);
                        const bool same = a.counter == v.counter && a.decodedIndex == v.decodedIndex && a.addr == v.addr &&
                                          a.lsa == v.lsa && endxA == core.endx;
                        if (!same && ++m_batchBad <= 20u)
                            std::fprintf(stderr, "[spu2-batch] check MISMATCH core %u v=%u n=%u counter %x/%x index %u/%u addr %x/%x lsa %x/%x endx %x/%x@@NL@@",
                                         c, i, frames, a.counter, v.counter, a.decodedIndex, v.decodedIndex, a.addr, v.addr,
                                         a.lsa, v.lsa, endxA, core.endx);
                        if ((++m_batchChecks & ((1ull << 22) - 1u)) == 0u)
                            std::fprintf(stderr, "[spu2-batch] check %llu batched steps, %llu mismatches@@NL@@",
                                         static_cast<unsigned long long>(m_batchChecks), static_cast<unsigned long long>(m_batchBad));
                    }
                    else
                    {
                        stepSilentFastN(core.endx, v, i, frames);
                    }
                }
                walk[c] = keep;
            }
        }''')
s = s.replace('@@NL@@', chr(92) + 'n')
sub('#include <intrin.h> // claude-spu2silent timing\n', '#include <intrin.h> // claude-spu2silent timing\n#include <immintrin.h> // claude-spu2batch _tzcnt_u32\n')
f.write_text(s, encoding='utf-8')
print('wrote', f)
