# patch_diag.py: adds the "[spu2]" activity line (PS2X_AUDIO_STATS=1) to src\emulator\core\iop_spu2.h.
# Run once on a fresh copy of claude-audio\src (iop_spu2.audio.h is the unpatched file).
from pathlib import Path

p = Path(__file__).resolve().parent / 'src' / 'emulator' / 'core' / 'iop_spu2.h'
s = p.read_text()


def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)


# Notes started.
rep("""                v.phase = Phase::Attack;
                core.endx &= ~(1u << (first + i));""",
    """                v.phase = Phase::Attack;
                core.endx &= ~(1u << (first + i));
                ++m_dKon[&core - m_cores.data()];""")

# Streamed sound data queued (and how often the queue was full and dropped).
rep("""            if (in.data.size() + bytes > kAdmaCapBytes)
                in.data.clear();""",
    """            if (in.data.size() + bytes > kAdmaCapBytes)
            {
                in.data.clear();
                ++m_dAdmaDrops[coreIndex & 1u];
            }
            m_dAdmaIn[coreIndex & 1u] += bytes;""")

# Per frame: voices sounding, peaks before/after the master volumes, AutoDMA frames played.
rep("""                        const int32_t s = voiceSample(core, v, i);""",
    """                        const int32_t s = voiceSample(core, v, i);
                        ++sounding;
                        voicePeak = std::max(voicePeak, s < 0 ? -s : s);""")
rep("""            for (uint32_t f = 0; f < frames; ++f)
            {
                int32_t mixL[2] = {0, 0}, mixR[2] = {0, 0};""",
    """            for (uint32_t f = 0; f < frames; ++f)
            {
                uint32_t sounding = 0u;
                int32_t voicePeak = 0;
                int32_t mixL[2] = {0, 0}, mixR[2] = {0, 0};""")
rep("""                    if (admaFrame(c, inL, inR))
                    {""",
    """                    if (admaFrame(c, inL, inR))
                    {
                        ++m_dAdmaFrames[c];
                        m_dAdmaPeak = std::max({m_dAdmaPeak, inL < 0 ? -inL : inL, inR < 0 ? -inR : inR});""")
rep("""                out[f * 2u] = static_cast<int16_t>(std::clamp(l, -32768, 32767));
                out[f * 2u + 1u] = static_cast<int16_t>(std::clamp(r, -32768, 32767));
            }
        }""",
    """                out[f * 2u] = static_cast<int16_t>(std::clamp(l, -32768, 32767));
                out[f * 2u + 1u] = static_cast<int16_t>(std::clamp(r, -32768, 32767));
                if (m_dStats)
                {
                    m_dVoicesMax = std::max(m_dVoicesMax, sounding);
                    m_dVoicePeak = std::max(m_dVoicePeak, voicePeak);
                    const int32_t pre = std::max({std::abs(mixL[0]), std::abs(mixL[1]), std::abs(mixR[0]), std::abs(mixR[1])});
                    m_dPrePeak = std::max(m_dPrePeak, pre);
                    m_dOutPeak = std::max({m_dOutPeak, std::abs(static_cast<int32_t>(out[f * 2u])),
                                           std::abs(static_cast<int32_t>(out[f * 2u + 1u]))});
                    if (++m_dFrames >= 96000u)
                        diagReport();
                }
            }
        }

        // claude-audiodiag: one line per 2 s of emulated sound (PS2X_AUDIO_STATS=1), lock held.
        // kon = notes started (core 0/1), voices = most voices sounding at once, peak voice/pre/out
        // = loudest voice sample, mix before the core 0 and master volumes, final output;
        // adma = streamed sound data per core: KB queued / KB played / KB pending (drops = queue
        // full), peak = loudest streamed sample; vol = master L/R, core 0 L/R, input (BVOL) per core.
        void diagReport()
        {
            const auto hex = [&](uint32_t off) { return static_cast<unsigned>(m_regs[off / 2u]); };
            std::fprintf(stderr,
                         "[spu2] kon %u/%u voices %u peak voice %d pre %d out %d adma0 %llu/%llu/%zu adma1 %llu/%llu/%zu"
                         " drops %u/%u peak %d admas %x/%x vol m %04x/%04x c0 %04x/%04x in0 %04x/%04x in1 %04x/%04x\\n",
                         m_dKon[0], m_dKon[1], m_dVoicesMax, m_dVoicePeak, m_dPrePeak, m_dOutPeak,
                         static_cast<unsigned long long>(m_dAdmaIn[0] / 1024u), static_cast<unsigned long long>(m_dAdmaFrames[0] * 4u / 1024u),
                         (m_adma[0].data.size() - m_adma[0].read) / 1024u,
                         static_cast<unsigned long long>(m_dAdmaIn[1] / 1024u), static_cast<unsigned long long>(m_dAdmaFrames[1] * 4u / 1024u),
                         (m_adma[1].data.size() - m_adma[1].read) / 1024u,
                         m_dAdmaDrops[0], m_dAdmaDrops[1], m_dAdmaPeak,
                         hex(0x1B0u), hex(0x400u + 0x1B0u),
                         hex(0x788u), hex(0x78Au), hex(0x760u), hex(0x762u), hex(0x76Cu), hex(0x76Eu),
                         hex(0x76Cu + 0x28u), hex(0x76Eu + 0x28u));
            m_dKon[0] = m_dKon[1] = 0u;
            m_dVoicesMax = 0u;
            m_dVoicePeak = m_dPrePeak = m_dOutPeak = m_dAdmaPeak = 0;
            m_dAdmaIn[0] = m_dAdmaIn[1] = m_dAdmaFrames[0] = m_dAdmaFrames[1] = 0u;
            m_dAdmaDrops[0] = m_dAdmaDrops[1] = 0u;
            m_dFrames = 0u;
        }""")

rep("""        uint32_t m_konLogs = 0u;""",
    """        uint32_t m_konLogs = 0u;
        // claude-audiodiag counters (producer side, under m_mutex).
        bool m_dStats = std::getenv("PS2X_AUDIO_STATS") && std::getenv("PS2X_AUDIO_STATS")[0] == '1';
        uint32_t m_dKon[2] = {0u, 0u}, m_dVoicesMax = 0u, m_dFrames = 0u, m_dAdmaDrops[2] = {0u, 0u};
        int32_t m_dVoicePeak = 0, m_dPrePeak = 0, m_dOutPeak = 0, m_dAdmaPeak = 0;
        uint64_t m_dAdmaIn[2] = {0u, 0u}, m_dAdmaFrames[2] = {0u, 0u};""")

p.write_text(s)
print('patched', p)
