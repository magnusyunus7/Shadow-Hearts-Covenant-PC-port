#pragma once

// Minimal SPU2 (PS2 sound processor) for the IOP emulator.
//
// Written from the public register documentation (PSX SPU description in "psx-spx" and the PS2
// SPU2 register layout), not from another emulator's code. Covers what Shadow Hearts' sound
// driver (LIBSD.IRX + SDRV_IOP.IRX) uses: 2 MB sound RAM filled by block DMA or the data port,
// 2 cores x 24 voices with PS-ADPCM decoding, pitch, ADSR envelopes, fixed volumes, key on/off,
// loop flags and ENDX, AutoDMA sound data input (PCM streams), and a dry stereo mix. Not yet:
// reverb, noise, pitch modulation, volume sweeps, SPU2 interrupts.
//
// Registers arrive from the IOP thread (write16/read16); audio is pulled from the host audio
// thread (mix). One mutex guards the whole state.

#include <algorithm>
#include <array>
#include <atomic> // claude-spu2ref
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
#include <intrin.h> // claude-spu2silent timing
#include <immintrin.h> // claude-spu2batch _tzcnt_u32

#include "audio_stretch.h"

namespace ps2x::iop::detail
{
    class Spu2
    {
    public:
        static constexpr uint32_t RamWords = 1024u * 1024u; // 2 MB as 16-bit words
        static constexpr uint32_t VoicesPerCore = 24u;

        Spu2() : m_ram(RamWords, 0u) { reset(); }

        void reset()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::fill(m_ram.begin(), m_ram.end(), 0u);
            m_regs.fill(0u);
            for (Core &c : m_cores)
                c = Core{};
            std::fill(m_ring.begin(), m_ring.end(), int16_t{0});
            m_ringRead = m_ringWrite = 0u;
            m_cycleAcc = 0u;
            m_stretchReset = true; // the audio thread resets its stretch state
            for (AdmaInput &in : m_adma)
                in = AdmaInput{};
            m_admaOn[0] = m_admaOn[1] = false;
        }

        // ---- AutoDMA (sound data input) -------------------------------------------------------
        //
        // With ADMAS (core register 0x1B0) set, the core's DMA channel does not write to sound
        // RAM at TSA. It feeds the core's sound data input instead, paced by the SPU2 at the
        // 48 kHz output rate: blocks of 512 bytes of left samples followed by 512 bytes of right
        // samples, 256 stereo frames per 1 KB, i.e. 4 bytes per frame. libsd's sceSdBlockTrans
        // uses this for PCM streams (Shadow Hearts' SDRV plays EE-streamed PCM this way).

        // True if AutoDMA is enabled for the core (lock not required: one 16-bit register).
        bool admaEnabled(uint32_t coreIndex)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return (m_regs[(coreIndex & 1u) * 0x200u + 0x1B0u / 2u] & 3u) != 0u;
        }

        // Queues one AutoDMA transfer for playback. The caller paces its completion.
        void admaPush(uint32_t coreIndex, const uint8_t *src, uint32_t bytes)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            AdmaInput &in = m_adma[coreIndex & 1u];
            // Drop data already played, then append. The cap only matters if output stalls.
            if (in.read > 0u)
            {
                in.data.erase(in.data.begin(), in.data.begin() + in.read);
                in.read = 0u;
            }
            if (in.data.size() + bytes > kAdmaCapBytes)
            {
                in.data.clear();
                ++m_dAdmaDrops[coreIndex & 1u];
            }
            m_dAdmaIn[coreIndex & 1u] += bytes;
            in.data.insert(in.data.end(), src, src + bytes);
            if (m_diag && m_admaLogs < 200u)
            {
                ++m_admaLogs;
                std::fprintf(stderr, "[spu2:adma] core=%u queued %u bytes (%zu pending)\n",
                             coreIndex & 1u, bytes, in.data.size());
            }
        }

        // ---- register interface (offset = address - 0x1F900000) -------------------------------

        void write16(uint32_t offset, uint16_t value)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            offset &= 0x7FEu;
            m_regs[offset / 2u] = value;

            const uint32_t coreIndex = coreOf(offset);
            if (coreIndex > 1u)
                return; // 0x760.. volume block: handled below via m_regs
            Core &core = m_cores[coreIndex];
            const uint32_t local = offset - coreIndex * 0x400u;

            if (local < 0x180u)
            {
                Voice &v = core.voices[local / 0x10u];
                switch (local & 0xFu)
                {
                case 0x0: v.volL = value; break;
                case 0x2: v.volR = value; break;
                case 0x4: v.pitch = value; break;
                case 0x6: v.adsr1 = value; break;
                case 0x8: v.adsr2 = value; break;
                case 0xA: v.envelope = static_cast<int32_t>(value & 0x7FFFu); break;
                default: break;
                }
                return;
            }
            if (local >= 0x1C0u && local < 0x1C0u + VoicesPerCore * 0xCu)
            {
                Voice &v = core.voices[(local - 0x1C0u) / 0xCu];
                switch ((local - 0x1C0u) % 0xCu)
                {
                case 0x0: v.ssa = (v.ssa & 0xFFFFu) | ((value & 0xFu) << 16); break;
                case 0x2: v.ssa = (v.ssa & 0xF0000u) | value; break;
                case 0x4: v.lsa = (v.lsa & 0xFFFFu) | ((value & 0xFu) << 16); v.lsaWritten = true; break;
                case 0x6: v.lsa = (v.lsa & 0xF0000u) | value; v.lsaWritten = true; break;
                case 0x8: v.nax = (v.nax & 0xFFFFu) | ((value & 0xFu) << 16); break;
                case 0xA: v.nax = (v.nax & 0xF0000u) | value; break;
                default: break;
                }
                return;
            }
            switch (local)
            {
            case 0x188: core.vmixL = (core.vmixL & 0xFF0000u) | value; break;
            case 0x18A: core.vmixL = (core.vmixL & 0xFFFFu) | ((value & 0xFFu) << 16); break;
            case 0x190: core.vmixR = (core.vmixR & 0xFF0000u) | value; break;
            case 0x192: core.vmixR = (core.vmixR & 0xFFFFu) | ((value & 0xFFu) << 16); break;
            case 0x1A0: keyOn(core, value, 0u); break;
            case 0x1A2: keyOn(core, value & 0xFFu, 16u); break;
            case 0x1A4: keyOff(core, value, 0u); break;
            case 0x1A6: keyOff(core, value & 0xFFu, 16u); break;
            case 0x1A8: core.tsa = (core.tsa & 0xFFFFu) | ((value & 0xFu) << 16); break;
            case 0x1AA: core.tsa = (core.tsa & 0xF0000u) | value; break;
            case 0x1AC: // data port: one 16-bit word into sound RAM at TSA
                m_ram[core.tsa & (RamWords - 1u)] = value;
                core.tsa = (core.tsa + 1u) & (RamWords - 1u);
                break;
            case 0x1B0: // ADMAS: AutoDMA off drops the queued sound data input
                if (((value & 3u) != 0u) != m_admaOn[coreIndex])
                {
                    // Rare (one per PCM stream start/stop): always logged.
                    m_admaOn[coreIndex] = (value & 3u) != 0u;
                    std::fprintf(stderr, "[spu2:adma] core=%u %s\n", coreIndex, m_admaOn[coreIndex] ? "on" : "off");
                }
                if ((value & 3u) == 0u)
                {
                    m_adma[coreIndex].data.clear();
                    m_adma[coreIndex].read = 0u;
                    m_adma[coreIndex].frame = 0u;
                }
                break;
            case 0x340: core.endx &= 0xFF0000u; break; // a write clears the ENDX flags
            case 0x342: core.endx &= 0x00FFFFu; break;
            default: break;
            }
        }

        // Returns true and the live value for registers the SPU2 computes; false otherwise
        // (the caller then returns the last written value).
        bool read16(uint32_t offset, uint16_t &out)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            offset &= 0x7FEu;
            const uint32_t coreIndex = coreOf(offset);
            if (coreIndex > 1u)
                return false;
            Core &core = m_cores[coreIndex];
            const uint32_t local = offset - coreIndex * 0x400u;
            if (local < 0x180u)
            {
                const Voice &v = core.voices[local / 0x10u];
                if ((local & 0xFu) == 0xA)
                {
                    out = static_cast<uint16_t>(v.envelope);
                    return true;
                }
                return false;
            }
            if (local >= 0x1C0u && local < 0x1C0u + VoicesPerCore * 0xCu)
            {
                const Voice &v = core.voices[(local - 0x1C0u) / 0xCu];
                switch ((local - 0x1C0u) % 0xCu)
                {
                case 0x8: out = static_cast<uint16_t>((v.addr >> 16) & 0xFu); return true;
                case 0xA: out = static_cast<uint16_t>(v.addr & 0xFFFFu); return true;
                default: return false;
                }
            }
            switch (local)
            {
            case 0x1A8: out = static_cast<uint16_t>((core.tsa >> 16) & 0xFu); return true;
            case 0x1AA: out = static_cast<uint16_t>(core.tsa & 0xFFFFu); return true;
            case 0x340: out = static_cast<uint16_t>(core.endx & 0xFFFFu); return true;
            case 0x342: out = static_cast<uint16_t>((core.endx >> 16) & 0xFFu); return true;
            default: return false;
            }
        }

        // Block DMA from IOP RAM into sound RAM at the core's TSA (bytes must be even).
        void dmaWrite(uint32_t coreIndex, const uint8_t *src, uint32_t bytes)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Core &core = m_cores[coreIndex & 1u];
            for (uint32_t i = 0; i + 1u < bytes; i += 2u)
            {
                m_ram[core.tsa & (RamWords - 1u)] = static_cast<uint16_t>(src[i] | (src[i + 1u] << 8));
                core.tsa = (core.tsa + 1u) & (RamWords - 1u);
            }
        }

        // ---- audio output (host audio thread) ------------------------------------------------

        // Emulated time: called with the EE cycles the emulator just ran. Produces 48 kHz
        // frames at the emulated rate into a buffer that the host audio thread drains, so when
        // the game runs slower than real time the sound gaps instead of looping stale stream
        // data.
        // claude-gtlite: advanceEeCycles without the mutex while no 48 kHz frame is due. The
        // accumulator is only used on the game thread (here and in reset()).
        // claude-gamefast: as advanceEeCyclesLite() when no sample is due; otherwise changes nothing and returns false.
        bool advanceQuiet(uint64_t eeCycles)
        {
            const uint64_t acc = m_cycleAcc + eeCycles * 48000ull;
            if (m_realtime || acc >= 294912000ull)
                return false;
            m_cycleAcc = acc;
            return true;
        }

        void advanceEeCyclesLite(uint64_t eeCycles)
        {
            constexpr uint64_t kEeClock = 294912000ull;
            if (m_realtime)
                return;
            const uint64_t acc = m_cycleAcc + eeCycles * 48000ull;
            if (acc < kEeClock)
            {
                m_cycleAcc = acc;
                return;
            }
            advanceEeCycles(eeCycles);
        }

        void advanceEeCycles(uint64_t eeCycles)
        {
            constexpr uint64_t kEeClock = 294912000ull;
            if (m_realtime)
                return;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cycleAcc += eeCycles * 48000ull;
            uint64_t frames = m_cycleAcc / kEeClock;
            m_cycleAcc %= kEeClock;
            while (frames > 0u)
            {
                const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(frames, 256u));
                int16_t tmp[512];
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
                        std::fprintf(stderr, "[spu2-silent] time: new %.0f, old %.0f TSC ticks per rendered frame (%.2fx; %llu calls, %.2f frames each)\n",
                                     t1, t2, t2 / t1, static_cast<unsigned long long>(calls),
                                     static_cast<double>(framesDone[0] + framesDone[1]) / static_cast<double>(calls));
                    }
                }
                else
                    render(tmp, n);
                for (uint32_t i = 0; i < n * 2u; ++i)
                {
                    m_ring[m_ringWrite] = tmp[i];
                    m_ringWrite = (m_ringWrite + 1u) % kRingSamples;
                    if (m_ringWrite == m_ringRead) // full: drop the oldest frame
                        m_ringRead = (m_ringRead + 2u) % kRingSamples;
                }
                frames -= n;
            }
        }

        // Host audio thread: fills `frames` interleaved stereo 16-bit frames at 48 kHz from
        // what the emulated SPU2 has produced; silence (fading from the last sample) if it is
        // behind.
        void mix(int16_t *out, uint32_t frames)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_realtime)
            {
                // PS2X_SPU2_REALTIME=1: voices advance in real time (correct pitch and tempo
                // of what is already in sound RAM, but streamed speech/music repeats when the
                // game is too slow to refill its buffers).
                render(out, frames);
                return;
            }
            if (m_stretchOn)
            {
                // claude-audio: take everything produced since the last call, then stretch it
                // to real time outside the lock (PS2X_AUDIO_STRETCH=0: the old path below).
                m_drain.clear();
                while (m_ringRead != m_ringWrite)
                {
                    m_drain.push_back(m_ring[m_ringRead]);
                    m_ringRead = (m_ringRead + 1u) % kRingSamples;
                }
                if (m_stretchReset)
                {
                    m_stretch.reset();
                    m_stretchReset = false;
                }
                lock.unlock();
                m_stretch.push(m_drain.data(), static_cast<uint32_t>(m_drain.size() / 2u));
                m_stretch.pull(out, frames);
                return;
            }
            // Keep latency bounded (~0.2 s) if the emulator ran ahead.
            const uint32_t buffered = (m_ringWrite + kRingSamples - m_ringRead) % kRingSamples;
            if (buffered > 9600u * 2u)
                m_ringRead = (m_ringWrite + kRingSamples - 4800u * 2u) % kRingSamples;
            for (uint32_t f = 0; f < frames; ++f)
            {
                for (uint32_t ch = 0; ch < 2u; ++ch)
                {
                    if (m_ringRead != m_ringWrite)
                    {
                        m_last[ch] = m_ring[m_ringRead];
                        m_ringRead = (m_ringRead + 1u) % kRingSamples;
                    }
                    else
                    {
                        m_last[ch] = static_cast<int16_t>(m_last[ch] * 31 / 32);
                    }
                    out[f * 2u + ch] = m_last[ch];
                }
            }
        }

    private:
        // Renders `frames` stereo frames from the current voice state (lock held).
        void render(int16_t *out, uint32_t frames)
        {
            const int32_t masterL = volume(m_regs[0x788u / 2u]); // core 1 MVOLL (final output)
            const int32_t masterR = volume(m_regs[0x78Au / 2u]);
            const int32_t core0L = volume(m_regs[0x760u / 2u]);  // core 0 MVOLL
            const int32_t core0R = volume(m_regs[0x762u / 2u]);
            // claude-spu2batch: voices Silent at the start step all frames now; the loop below walks
            // the others (see patch_batch.py).
            uint32_t walk[2] = {(1u << VoicesPerCore) - 1u, (1u << VoicesPerCore) - 1u};
            if (s_batchMode != 0 && s_silentMode == 1 && frames != 0u)
                batchSilent(frames, walk);
            for (uint32_t f = 0; f < frames; ++f)
            {
                uint32_t sounding = 0u;
                int32_t voicePeak = 0;
                int32_t mixL[2] = {0, 0}, mixR[2] = {0, 0};
                for (uint32_t c = 0; c < 2u; ++c)
                {
                    Core &core = m_cores[c];
                    for (uint32_t bits = walk[c]; bits != 0u; bits &= bits - 1u) // claude-spu2batch
                    {
                        const uint32_t i = static_cast<uint32_t>(_tzcnt_u32(bits));
                        Voice &v = core.voices[i];
                        if (v.phase == Phase::Off)
                            continue;
                        if (v.phase == Phase::Silent)
                        {
                            stepSilent(core, v, i);
                            continue;
                        }
                        const int32_t s = voiceSample(core, v, i);
                        ++sounding;
                        voicePeak = std::max(voicePeak, s < 0 ? -s : s);
                        if (core.vmixL & (1u << i))
                            mixL[c] += (s * volume(v.volL)) >> 15;
                        if (core.vmixR & (1u << i))
                            mixR[c] += (s * volume(v.volR)) >> 15;
                    }
                }
                // Sound data input (AutoDMA), at the core's BVOL (0x76C/0x76E + core * 0x28).
                for (uint32_t c = 0; c < 2u; ++c)
                {
                    int32_t inL = 0, inR = 0;
                    if (admaFrame(c, inL, inR))
                    {
                        ++m_dAdmaFrames[c];
                        m_dAdmaPeak = std::max({m_dAdmaPeak, inL < 0 ? -inL : inL, inR < 0 ? -inR : inR});
                        mixL[c] += (inL * volume(m_regs[(0x76Cu + c * 0x28u) / 2u])) >> 15;
                        mixR[c] += (inR * volume(m_regs[(0x76Eu + c * 0x28u) / 2u])) >> 15;
                    }
                }
                // Core 0 feeds core 1 on the PS2; both end up in the final output here.
                int32_t l = ((mixL[0] * core0L) >> 15) + mixL[1];
                int32_t r = ((mixR[0] * core0R) >> 15) + mixR[1];
                l = (l * masterL) >> 15;
                r = (r * masterR) >> 15;
                out[f * 2u] = static_cast<int16_t>(std::clamp(l, -32768, 32767));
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
                         " drops %u/%u peak %d admas %x/%x vol m %04x/%04x c0 %04x/%04x in0 %04x/%04x in1 %04x/%04x\n",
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
        }

        // Next stereo frame of a core's AutoDMA input; false when nothing is queued.
        bool admaFrame(uint32_t c, int32_t &l, int32_t &r)
        {
            AdmaInput &in = m_adma[c];
            if (in.read + 1024u > in.data.size())
                return false;
            const uint8_t *block = in.data.data() + in.read;
            const uint32_t i = in.frame * 2u;
            l = static_cast<int16_t>(block[i] | (block[i + 1u] << 8));
            r = static_cast<int16_t>(block[512u + i] | (block[512u + i + 1u] << 8));
            if (++in.frame == 256u)
            {
                in.frame = 0u;
                in.read += 1024u;
            }
            return true;
        }

        struct AdmaInput
        {
            std::vector<uint8_t> data;
            size_t read = 0u;    // start of the current 1 KB block
            uint32_t frame = 0u; // frame within the block (0..255)
        };
        static constexpr size_t kAdmaCapBytes = 1u << 20;

        // Silent: the envelope has reached 0 (release finished, or an end block without
        // repeat). On the SPU2 such a voice keeps stepping through sound RAM and still sets
        // ENDX at loop-end blocks. Sound drivers rely on that: SDRV frees a voice only once it
        // sees ENDX set and ENVX = 0. Stopping the voice instead leaked one voice per keyed-off
        // looping sound until no voice was left (Shadow Hearts: "##L:[-3]" / StreamAlloc err,
        // the game stuck after a long boss battle). Off = never keyed on since reset.
        enum class Phase : uint8_t { Off, Attack, Decay, Sustain, Release, Silent };

        struct Voice
        {
            uint16_t volL = 0, volR = 0, pitch = 0, adsr1 = 0, adsr2 = 0;
            uint32_t ssa = 0, lsa = 0, nax = 0;
            bool lsaWritten = false;
            uint32_t addr = 0;      // current block (16-bit word address, 8 words per block)
            uint32_t counter = 0;   // 4.12 position inside the decoded block
            int32_t decoded[28] = {};
            uint32_t decodedIndex = 28;
            int32_t hist1 = 0, hist2 = 0;
            int32_t prevSample = 0;
            int32_t envelope = 0;
            uint32_t envWait = 0;
            Phase phase = Phase::Off;
        };

        struct Core
        {
            std::array<Voice, VoicesPerCore> voices{};
            uint32_t vmixL = 0, vmixR = 0;
            uint32_t tsa = 0;
            uint32_t endx = 0;
        };

        static uint32_t coreOf(uint32_t offset)
        {
            if (offset < 0x400u)
                return 0u;
            if (offset < 0x760u)
                return offset < 0x400u + 0x360u ? 1u : 2u;
            return 2u;
        }

        // Fixed volume: bits 0-14 are volume/2 as a signed 15-bit value. Sweep mode (bit 15)
        // is not emulated yet: such voices play at their last fixed level, or full if none.
        static int32_t volume(uint16_t reg)
        {
            if (reg & 0x8000u)
                return 0x7FFF;
            int32_t v = reg & 0x7FFF;
            if (v & 0x4000)
                v -= 0x8000;
            return std::clamp(v * 2, -0x8000, 0x7FFF);
        }

        void keyOn(Core &core, uint32_t mask, uint32_t first)
        {
            for (uint32_t i = 0; i < 16u && first + i < VoicesPerCore; ++i)
            {
                if (!(mask & (1u << i)))
                    continue;
                Voice &v = core.voices[first + i];
                if (m_diag && m_konLogs < 400u)
                {
                    ++m_konLogs;
                    std::fprintf(stderr, "[spu2:voice] core=%u v=%u ssa=%05x pitch=%04x vol=%04x/%04x adsr=%04x/%04x\n",
                                 static_cast<unsigned>(&core - m_cores.data()), first + i, v.ssa, v.pitch, v.volL, v.volR,
                                 v.adsr1, v.adsr2);
                }
                v.addr = v.ssa;
                v.counter = 0;
                v.decodedIndex = 28;
                v.hist1 = v.hist2 = 0;
                v.prevSample = 0;
                v.envelope = 0;
                v.envWait = 0;
                v.lsaWritten = false;
                v.phase = Phase::Attack;
                core.endx &= ~(1u << (first + i));
                ++m_dKon[&core - m_cores.data()];
            }
        }

        void keyOff(Core &core, uint32_t mask, uint32_t first)
        {
            for (uint32_t i = 0; i < 16u && first + i < VoicesPerCore; ++i)
            {
                if (!(mask & (1u << i)))
                    continue;
                Voice &v = core.voices[first + i];
                if (v.phase != Phase::Off && v.phase != Phase::Silent)
                {
                    v.phase = Phase::Release;
                    v.envWait = 0;
                }
            }
        }

        // Decodes the PS-ADPCM block at v.addr (8 words = 16 bytes = 28 samples) and handles
        // its loop flags. Returns false if the voice ended.
        bool decodeBlock(Core &core, Voice &v, uint32_t voiceIndex)
        {
            static constexpr int32_t kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
            const uint32_t base = v.addr & (RamWords - 1u) & ~7u;
            const uint16_t w0 = m_ram[base];
            const uint32_t shift = w0 & 0xFu;
            const uint32_t filter = std::min<uint32_t>((w0 >> 4) & 0x7u, 4u);
            const uint32_t flags = (w0 >> 8) & 0xFFu;
            if (flags & 0x4u)
            {
                if (!v.lsaWritten)
                    v.lsa = base; // loop start flag
            }
            const int32_t f0 = kFilter[filter][0], f1 = kFilter[filter][1];
            for (uint32_t n = 0; n < 28u; ++n)
            {
                const uint16_t w = m_ram[(base + 1u + n / 4u) & (RamWords - 1u)];
                int32_t nib = (w >> ((n & 3u) * 4u)) & 0xF;
                if (nib & 0x8)
                    nib -= 16;
                int32_t s = (nib << 12) >> (shift > 12 ? 9 : shift);
                s += (v.hist1 * f0 + v.hist2 * f1 + 32) >> 6;
                s = std::clamp(s, -32768, 32767);
                v.hist2 = v.hist1;
                v.hist1 = s;
                v.decoded[n] = s;
            }
            v.decodedIndex = 0;

            if (flags & 0x1u) // loop end
            {
                core.endx |= 1u << voiceIndex;
                if (flags & 0x2u)
                {
                    v.addr = v.lsa; // repeat
                }
                else
                {
                    // End without repeat: the hardware jumps to the loop address and keeps
                    // playing with the envelope forced to 0 (released), so ENDX keeps being set.
                    v.addr = v.lsa;
                    v.envelope = 0;
                    v.phase = Phase::Silent;
                    return true;
                }
            }
            else
            {
                v.addr = (base + 8u) & (RamWords - 1u);
            }
            return true;
        }

        // Advances a silent voice by one output sample: only the block flags matter.
        // claude-spu2silent: see patch_silent.py.
        static int silentMode()
        {
            static const int mode = []
            {
                const char *e = std::getenv("PS2X_SPU2_SILENT");
                const int m = !e || !e[0] ? 1 : (e[0] == '0' ? 0 : (e[0] == '2' ? 2 : (e[0] == '3' ? 3 : 1)));
                std::fprintf(stderr, "[spu2-silent] silent voices %s (PS2X_SPU2_SILENT=%d)\n",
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
        // claude-spu2batch: see patch_batch.py.
        static int batchMode()
        {
            const char *e = std::getenv("PS2X_SPU2_BATCH");
            const int m = !e || !e[0] ? 1 : (e[0] == '0' ? 0 : (e[0] == '2' ? 2 : 1));
            std::fprintf(stderr, "[spu2-batch] silent voices step once per mix call: %s (PS2X_SPU2_BATCH=%d)\n",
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
                            std::fprintf(stderr, "[spu2-batch] check MISMATCH core %u v=%u n=%u counter %x/%x index %u/%u addr %x/%x lsa %x/%x endx %x/%x\n",
                                         c, i, frames, a.counter, v.counter, a.decodedIndex, v.decodedIndex, a.addr, v.addr,
                                         a.lsa, v.lsa, endxA, core.endx);
                        if ((++m_batchChecks & ((1ull << 22) - 1u)) == 0u)
                            std::fprintf(stderr, "[spu2-batch] check %llu batched steps, %llu mismatches\n",
                                         static_cast<unsigned long long>(m_batchChecks), static_cast<unsigned long long>(m_batchBad));
                    }
                    else
                    {
                        stepSilentFastN(core.endx, v, i, frames);
                    }
                }
                walk[c] = keep;
            }
        }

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
                    std::fprintf(stderr, "[spu2-silent] check MISMATCH v=%u counter %x/%x index %u/%u addr %x/%x lsa %x/%x endx %x/%x\n",
                                 voiceIndex, a.counter, v.counter, a.decodedIndex, v.decodedIndex, a.addr, v.addr, a.lsa, v.lsa,
                                 endxA, core.endx);
                if ((checked & ((1ull << 24) - 1u)) == 0u)
                    std::fprintf(stderr, "[spu2-silent] check %llu steps, %llu mismatches\n",
                                 static_cast<unsigned long long>(checked), static_cast<unsigned long long>(bad));
                return;
            }
            stepSilentOld(core, v, voiceIndex);
        }

        void stepSilentOld(Core &core, Voice &v, uint32_t voiceIndex)
        {
            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu);
            while (v.counter >= 0x1000u)
            {
                v.counter -= 0x1000u;
                if (++v.decodedIndex < 28u)
                    continue;
                v.decodedIndex = 0;
                const uint32_t base = v.addr & (RamWords - 1u) & ~7u;
                const uint32_t flags = (m_ram[base] >> 8) & 0xFFu;
                if ((flags & 0x4u) && !v.lsaWritten)
                    v.lsa = base;
                if (flags & 0x1u)
                {
                    core.endx |= 1u << voiceIndex;
                    v.addr = v.lsa;
                }
                else
                {
                    v.addr = (base + 8u) & (RamWords - 1u);
                }
            }
        }

        int32_t voiceSample(Core &core, Voice &v, uint32_t voiceIndex)
        {
            // Advance the sample position by the pitch (0x1000 = 48 kHz).
            if (v.decodedIndex >= 28u)
                decodeBlock(core, v, voiceIndex);
            if (v.phase == Phase::Silent)
                return 0;
            const int32_t cur = v.decoded[std::min<uint32_t>(v.decodedIndex, 27u)];
            const int32_t frac = static_cast<int32_t>(v.counter & 0xFFFu);
            const int32_t sample = v.prevSample + (((cur - v.prevSample) * frac) >> 12);

            v.counter += std::min<uint32_t>(v.pitch, 0x3FFFu);
            while (v.counter >= 0x1000u)
            {
                v.counter -= 0x1000u;
                v.prevSample = v.decoded[std::min<uint32_t>(v.decodedIndex, 27u)];
                if (++v.decodedIndex >= 28u)
                {
                    decodeBlock(core, v, voiceIndex);
                    if (v.phase == Phase::Silent)
                        return 0;
                }
            }

            stepEnvelope(v);
            return (sample * v.envelope) >> 15;
        }

        // ADSR, following the documented envelope rule: every 2^max(0, shift-11) samples the
        // level changes by step << max(0, 11-shift); exponential increase above 0x6000 is 4x
        // slower; exponential decrease scales the step by level/0x8000.
        void envelopeTick(Voice &v, bool exponential, bool decrease, uint32_t shift, int32_t step)
        {
            uint32_t cycles = 1u << (shift > 11u ? shift - 11u : 0u);
            int32_t delta = step << (shift < 11u ? 11u - shift : 0u);
            if (exponential && !decrease && v.envelope > 0x6000)
                cycles *= 4u;
            if (exponential && decrease)
                delta = (delta * v.envelope) >> 15;
            if (++v.envWait < cycles)
                return;
            v.envWait = 0;
            v.envelope = std::clamp(v.envelope + delta, 0, 0x7FFF);
        }

        void stepEnvelope(Voice &v)
        {
            switch (v.phase)
            {
            case Phase::Attack:
            {
                const bool exp = (v.adsr1 & 0x8000u) != 0u;
                const uint32_t shift = (v.adsr1 >> 10) & 0x1Fu;
                const int32_t step = 7 - static_cast<int32_t>((v.adsr1 >> 8) & 3u);
                envelopeTick(v, exp, false, shift, step);
                if (v.envelope >= 0x7FFF)
                {
                    v.phase = Phase::Decay;
                    v.envWait = 0;
                }
                break;
            }
            case Phase::Decay:
            {
                const uint32_t shift = (v.adsr1 >> 4) & 0xFu;
                envelopeTick(v, true, true, shift, -8);
                const int32_t sustainLevel = static_cast<int32_t>(((v.adsr1 & 0xFu) + 1u) * 0x800u);
                if (v.envelope <= sustainLevel)
                {
                    v.phase = Phase::Sustain;
                    v.envWait = 0;
                }
                break;
            }
            case Phase::Sustain:
            {
                const bool exp = (v.adsr2 & 0x8000u) != 0u;
                const bool dec = (v.adsr2 & 0x4000u) != 0u;
                const uint32_t shift = (v.adsr2 >> 8) & 0x1Fu;
                const int32_t raw = static_cast<int32_t>((v.adsr2 >> 6) & 3u);
                envelopeTick(v, exp, dec, shift, dec ? (-8 + raw) : (7 - raw));
                break;
            }
            case Phase::Release:
            {
                const bool exp = (v.adsr2 & 0x20u) != 0u;
                const uint32_t shift = v.adsr2 & 0x1Fu;
                envelopeTick(v, exp, true, shift, -8);
                if (v.envelope <= 0)
                {
                    // Released to 0. The voice keeps running silently (see stepSilent).
                    v.envelope = 0;
                    v.phase = Phase::Silent;
                }
                break;
            }
            default:
                break;
            }
        }

        static constexpr uint32_t kRingSamples = 48000u * 2u; // 1 s of stereo
        std::mutex m_mutex;
        std::vector<int16_t> m_ring = std::vector<int16_t>(kRingSamples, 0);
        uint32_t m_ringRead = 0u, m_ringWrite = 0u;
        int16_t m_last[2] = {0, 0};
        uint64_t m_cycleAcc = 0u;
        std::vector<uint16_t> m_ram;
        std::array<uint16_t, 0x800u / 2u> m_regs{};
        std::array<Core, 2> m_cores{};
        bool m_diag = std::getenv("PS2X_SPU2DIAG") != nullptr;
        bool m_realtime = std::getenv("PS2X_SPU2_REALTIME") != nullptr;
        uint32_t m_konLogs = 0u;
        // claude-audiodiag counters (producer side, under m_mutex).
        bool m_dStats = std::getenv("PS2X_AUDIO_STATS") && std::getenv("PS2X_AUDIO_STATS")[0] == '1';
        uint32_t m_dKon[2] = {0u, 0u}, m_dVoicesMax = 0u, m_dFrames = 0u, m_dAdmaDrops[2] = {0u, 0u};
        int32_t m_dVoicePeak = 0, m_dPrePeak = 0, m_dOutPeak = 0, m_dAdmaPeak = 0;
        uint64_t m_dAdmaIn[2] = {0u, 0u}, m_dAdmaFrames[2] = {0u, 0u};
        std::array<AdmaInput, 2> m_adma{};
        bool m_admaOn[2] = {false, false};
        uint32_t m_admaLogs = 0u;
        // claude-audio (consumer side: the audio thread only, except m_stretchReset)
        bool m_stretchOn = !(std::getenv("PS2X_AUDIO_STRETCH") && std::getenv("PS2X_AUDIO_STRETCH")[0] == '0');
        bool m_stretchReset = false;
        std::vector<int16_t> m_drain;
        AudioStretch m_stretch;
    };

    // The one SPU2 of the emulated IOP.
    // claude-spu2ref: the first call builds the instance through the function-local static as before
    // and keeps its address; later calls read the address instead of passing the static's thread-safe
    // start-up check. PS2X_SPU2_REF=0: always through the static.
    inline std::atomic<Spu2 *> g_spu2Ref{nullptr};
    __declspec(noinline) inline Spu2 &spu2Slow()
    {
        static Spu2 instance;
        static const bool keep = []
        {
            const char *e = std::getenv("PS2X_SPU2_REF");
            const bool on = !(e && e[0] == '0');
            std::fprintf(stderr, "[spu2ref] SPU2 instance kept after the first call: %s (PS2X_SPU2_REF=%d)\n",
                         on ? "on" : "off", on ? 1 : 0);
            return on;
        }();
        if (keep)
            g_spu2Ref.store(&instance, std::memory_order_release);
        return instance;
    }
    __forceinline Spu2 &spu2()
    {
        if (Spu2 *p = g_spu2Ref.load(std::memory_order_acquire))
            return *p;
        return spu2Slow();
    }
}
