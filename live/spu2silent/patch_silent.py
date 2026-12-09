# patch_silent.py: silent SPU2 voices step in one go (claude-spu2silent). Patches this folder's
# src/emulator/core/iop_spu2.h (a copy of claude-iopfast2's IOP sources). Both objects that include it
# (iop_emulator.obj and iop_memory.obj) are rebuilt from this tree, because the linker keeps one copy
# of the header's inline functions (the linked Spu2::render came from iop_memory.obj). Only member
# functions are added, no data members, so the class layout does not change.
#
# A voice whose envelope has run out keeps stepping through sound RAM so the sound driver still sees
# its loop-end flags (ENDX). stepSilent did that one sample position at a time, storing and
# reloading the position each step; in bench profiles that loop is about half of Spu2::render's
# time. The new stepSilent works out how many positions the voice moves (counter >> 12), skips
# straight to each 28-sample block boundary and visits the blocks in the same order with the same
# flag reads, loop-start and ENDX updates and address changes. Counter, position and addresses end
# the same.
#
# PS2X_SPU2_SILENT=0: the old loop. =2: check mode: every call runs both on copies and compares the
# voice and ENDX ("[spu2-silent] check"). =3: timing: old and new alternate every 4096 render calls,
# TSC ticks per rendered frame for each ("[spu2-silent] time").
from pathlib import Path

f = Path(__file__).resolve().parent / 'src' / 'emulator' / 'core' / 'iop_spu2.h'
s = f.read_text(encoding='utf-8')
assert 'claude-spu2silent' not in s


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
    s = s.replace(old, new)


sub('''        void stepSilent(Core &core, Voice &v, uint32_t voiceIndex)
        {
            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu);''', '''        // claude-spu2silent: see patch_silent.py.
        static int silentMode()
        {
            static const int mode = []
            {
                const char *e = std::getenv("PS2X_SPU2_SILENT");
                const int m = !e || !e[0] ? 1 : (e[0] == '0' ? 0 : (e[0] == '2' ? 2 : (e[0] == '3' ? 3 : 1)));
                std::fprintf(stderr, "[spu2-silent] silent voices %s (PS2X_SPU2_SILENT=%d)\\n",
                             m == 0 ? "step one position at a time" : (m == 2 ? "step both ways, compared" :
                             (m == 3 ? "alternate old and new, timed" : "step in one go")), m);
                return m;
            }();
            return mode;
        }
        // Timing mode: which loop the current render call uses (game thread; render runs under m_mutex).
        static bool &silentUseOld()
        {
            static bool old = false;
            return old;
        }

        void stepSilentFast(uint32_t &endx, Voice &v, uint32_t voiceIndex)
        {
            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu);
            if (v.counter < 0x1000u)
                return;
            uint32_t k = v.counter >> 12; // positions to move
            v.counter &= 0xFFFu;
            const uint32_t d = v.decodedIndex;
            const uint32_t first = d >= 27u ? 1u : 28u - d; // positions until the next block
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

        // Read once at start-up: calling silentMode() per step costs a thread-safe-static check (TLS) each
        // time. A static data member does not change the class layout.
        static inline const int s_silentMode = silentMode();

        void stepSilent(Core &core, Voice &v, uint32_t voiceIndex)
        {
            const int mode = s_silentMode;
            if (mode == 1 || (mode == 3 && !silentUseOld()))
            {
                stepSilentFast(core.endx, v, voiceIndex);
                return;
            }
            if (mode == 2)
            {
                static uint64_t checked = 0, bad = 0;
                Voice a = v;
                uint32_t endxA = core.endx;
                stepSilentFast(endxA, a, voiceIndex);
                stepSilentOld(core, v, voiceIndex);
                const bool same = a.counter == v.counter && a.decodedIndex == v.decodedIndex && a.addr == v.addr &&
                                  a.lsa == v.lsa && endxA == core.endx;
                ++checked;
                if (!same && ++bad <= 20u)
                    std::fprintf(stderr, "[spu2-silent] check MISMATCH v=%u counter %x/%x index %u/%u addr %x/%x lsa %x/%x endx %x/%x\\n",
                                 voiceIndex, a.counter, v.counter, a.decodedIndex, v.decodedIndex, a.addr, v.addr, a.lsa, v.lsa,
                                 endxA, core.endx);
                if ((checked & ((1ull << 24) - 1u)) == 0u)
                    std::fprintf(stderr, "[spu2-silent] check %llu steps, %llu mismatches\\n",
                                 static_cast<unsigned long long>(checked), static_cast<unsigned long long>(bad));
                return;
            }
            stepSilentOld(core, v, voiceIndex);
        }

        void stepSilentOld(Core &core, Voice &v, uint32_t voiceIndex)
        {
            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu);''')

# Timing mode around the render call in advanceEeCycles (the emulated-time path).
sub('''                int16_t tmp[512];
                render(tmp, n);''', '''                int16_t tmp[512];
                if (s_silentMode == 3) // claude-spu2silent timing
                {
                    static uint64_t calls = 0, ticks[2] = {}, framesDone[2] = {};
                    const int old = static_cast<int>((calls++ >> 12) & 1u);
                    silentUseOld() = old != 0;
                    const uint64_t t0 = __rdtsc();
                    render(tmp, n);
                    ticks[old] += __rdtsc() - t0;
                    framesDone[old] += n;
                    if ((calls & ((1ull << 18) - 1u)) == 0u && framesDone[0] != 0u && framesDone[1] != 0u)
                    {
                        const double t1 = static_cast<double>(ticks[0]) / static_cast<double>(framesDone[0]);
                        const double t2 = static_cast<double>(ticks[1]) / static_cast<double>(framesDone[1]);
                        std::fprintf(stderr, "[spu2-silent] time: new %.0f, old %.0f TSC ticks per rendered frame (%.2fx; %llu calls, %.2f frames each)\\n",
                                     t1, t2, t2 / t1, static_cast<unsigned long long>(calls),
                                     static_cast<double>(framesDone[0] + framesDone[1]) / static_cast<double>(calls));
                    }
                }
                else
                    render(tmp, n);''')

sub('#include <vector>\n', '#include <vector>\n#include <intrin.h> // claude-spu2silent timing\n')
f.write_text(s, encoding='utf-8')
print('patched', f)
