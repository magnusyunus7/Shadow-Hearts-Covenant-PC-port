# Writes this folder's vu_core.cpp: claude-vuaot's VU1 core, but while a translated VU1 program runs,
# the XGKICK (PATH1) transfer catches up in runs of qwords instead of one VU cycle at a time.
# kickAdvance used to call progressXgkick once per cycle up to the program's current cycle; each call
# added one credit and copied a qword (16 bytes) from VU memory every second cycle. All those copies
# read VU memory as it is at that call, so inside a GIFtag's body (tag known, not finished) the next
# n qwords can be copied in one go: the k-th lands at cycle now + need + 2(k-1), the same cycle as
# before. GIFtags themselves, errors and the cycle the transfer ends on still go through
# progressXgkick / finishXgkick, and the transfer ends on the same cycle as before.
# PS2X_VU1_KICK_BULK=0 = one cycle at a time again.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-vuaot' / 'vu_core.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:100], src.count(old))
    src = src.replace(old, new)


sub('''    // Cycle at which the active PATH1 transfer ends (fails, if error), from the
    // current VU memory: the core's progressXgkick, one GIFtag at a time.
''', '''    // claude-kickbulk: PS2X_VU1_KICK_BULK=0 = PATH1 catch-up one cycle at a time.
    bool kickBulkEnabled()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_VU1_KICK_BULK");
            const bool e = !(v && v[0] == '0');
            std::fprintf(stderr, "[vu1-kick] XGKICK catch-up in runs of qwords: %s\\n",
                         e ? "on (PS2X_VU1_KICK_BULK=0 = off)" : "off (PS2X_VU1_KICK_BULK=0)");
            return e;
        }();
        return on;
    }

    // Cycle at which the active PATH1 transfer ends (fails, if error), from the
    // current VU memory: the core's progressXgkick, one GIFtag at a time.
''')

sub('''            static constexpr auto kickAdvance = [](vu1aot::Ctx &c, uint64_t last)
            {
                auto *self = static_cast<VU1Interpreter *>(c.vu);
                while (self->m_xgkick.active && c.kickCycle < last)
                {
                    ++c.kickCycle;
                    self->m_cycle = c.kickCycle;
                    self->m_state.cycles = c.kickCycle;
                    self->progressXgkick();
                }
                c.kickActive = self->m_xgkick.active;
            };''', '''            static constexpr auto kickAdvance = [](vu1aot::Ctx &c, uint64_t last)
            {
                auto *self = static_cast<VU1Interpreter *>(c.vu);
                auto &k = self->m_xgkick;
                const bool bulk = kickBulkEnabled() && self->m_activeVuData &&
                                  self->m_activeVuDataSize == PS2_VU1_DATA_SIZE;
                while (k.active && c.kickCycle < last)
                {
                    // claude-kickbulk: inside a GIFtag body the next qword needs (2 - credit)
                    // cycles and every further one 2; copy as many as fit before 'last' and
                    // before the tag ends, then do the tag-end step progressXgkick would.
                    if (bulk && k.currentTagEnd != 0u && k.cycleCredit < 2u && k.copiedBytes < k.currentTagEnd)
                    {
                        const uint64_t need = 2u - k.cycleCredit;
                        const uint64_t span = last - c.kickCycle;
                        if (span >= need)
                        {
                            const uint64_t fit = 1u + (span - need) / 2u;
                            const uint32_t rest = (k.currentTagEnd - k.copiedBytes) / 16u;
                            const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(fit, rest));
                            if (n != 0u)
                            {
                                uint8_t *dst = k.packet.data() + k.copiedBytes;
                                uint32_t from = (k.sourceAddress + k.copiedBytes) & (PS2_VU1_DATA_SIZE - 1u);
                                uint32_t left = n * 16u;
                                while (left != 0u)
                                {
                                    const uint32_t chunk = std::min(left, PS2_VU1_DATA_SIZE - from);
                                    std::memcpy(dst, self->m_activeVuData + from, chunk);
                                    dst += chunk;
                                    left -= chunk;
                                    from = 0u;
                                }
                                k.copiedBytes += n * 16u;
                                k.cycleCredit = 0u;
                                c.kickCycle += need + 2ull * (n - 1u);
                                self->m_cycle = c.kickCycle;
                                self->m_state.cycles = c.kickCycle;
                                if (k.copiedBytes >= k.currentTagEnd)
                                {
                                    if (k.currentTagEop)
                                        self->finishXgkick();
                                    else
                                    {
                                        k.currentTagEnd = 0u;
                                        k.currentTagEop = false;
                                    }
                                }
                                continue;
                            }
                        }
                    }
                    ++c.kickCycle;
                    self->m_cycle = c.kickCycle;
                    self->m_state.cycles = c.kickCycle;
                    self->progressXgkick();
                }
                c.kickActive = k.active;
            };''')

(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'vu_core.cpp')
