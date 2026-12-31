#pragma once

// claude-audio: time stretch for the SPU2 output.
//
// The SPU2 produces 48 kHz frames at the emulated rate. When the game runs slower than real
// time (battles at ~20 vblanks/s instead of 60), it produces less sound than the host plays,
// and playing it as it comes gives short bursts separated by silence. This stretches the
// produced sound to fill real time instead, keeping its pitch (WSOLA: overlapping segments of
// the input, each placed where it best matches the end of the previous one). When the game
// keeps up, the tempo is exactly 1 and the output is the input sample for sample.
//
// Consumer side only (host audio thread): push() the frames produced since the last call,
// then pull() the frames the device wants.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace ps2x::iop::detail
{
    class AudioStretch
    {
    public:
        static constexpr uint32_t kSeq = 1920u;     // segment length, 40 ms
        static constexpr uint32_t kOverlap = 384u;  // crossfade, 8 ms
        static constexpr uint32_t kSeek = 720u;     // search window, 15 ms
        static constexpr uint32_t kStepNeed = kSeq + kSeek;

        AudioStretch()
        {
            // claude-smoothaudio: steadier tempo (see patch_smooth.py).
            const char *sm = std::getenv("PS2X_AUDIO_SMOOTH");
            m_smooth = !(sm && sm[0] == '0');
            if (const char *s = std::getenv("PS2X_AUDIO_SMOOTH_SEC"); s && *s)
                m_rateSec = std::clamp(std::atof(s), 0.1, 10.0);
            else
                m_rateSec = m_smooth ? 1.5 : 0.25;
            if (const char *s = std::getenv("PS2X_AUDIO_SMOOTH_SLEW"); s && *s)
                m_slew = std::clamp(std::atof(s), 0.01, 100.0);
            if (m_smooth)
                std::fprintf(stderr, "[audio] smooth tempo: rate over %.2f s, tempo changes at most %.2f per s (PS2X_AUDIO_SMOOTH=0 = old)\n",
                             m_rateSec, m_slew);
            else
                std::fprintf(stderr, "[audio] old tempo control (PS2X_AUDIO_SMOOTH=0)\n");
            const char *t = std::getenv("PS2X_AUDIO_TARGET_MS");
            const int ms = t ? std::atoi(t) : (m_smooth ? 250 : 150);
            m_target = static_cast<double>(std::clamp(ms, 60, 500)) * 48.0;
            m_max = m_target * (m_smooth ? 4.0 : 2.5); // claude-smoothaudio: more room while easing
            m_stats = std::getenv("PS2X_AUDIO_STATS") != nullptr;
            m_mid.resize(kOverlap * 2u);
        }

        void reset()
        {
            m_in.clear();
            m_inPos = 0.0;
            m_primed = false;
            m_out.clear();
            m_outHead = 0u;
            m_rate = 1.0;
            m_pushed = 0u;
        }

        // Frames the emulated SPU2 produced since the last pull (interleaved stereo).
        void push(const int16_t *frames, uint32_t count)
        {
            m_in.insert(m_in.end(), frames, frames + count * 2u);
            m_pushed += count;
        }

        // Fills `frames` interleaved stereo frames for the host device.
        void pull(int16_t *out, uint32_t frames)
        {
            if (frames == 0u)
                return;
            // Production rate (input frames per output frame), smoothed over ~0.25 s.
            const double inst = static_cast<double>(m_pushed) / frames;
            m_pushed = 0u;
            const double a = 1.0 - std::exp(-static_cast<double>(frames) / (48000.0 * m_rateSec));
            m_rate += a * (inst - m_rate);

            if (inFrames() - m_inPos > m_max)
            {
                // Far ahead (the game ran faster than real time): drop to the target latency.
                m_inPos = inFrames() - m_target;
                m_primed = false;
                ++m_jumps;
            }
            if (!m_primed && inFrames() - m_inPos >= m_target)
                prime();
            // Buffered sound: input not yet used plus stretched output not yet played (under one
            // segment); the input part is what can run dry.
            const double ahead = inFrames() - m_inPos;
            const double fill = ahead + static_cast<double>(m_out.size() - m_outHead) / 2.0;
            // Tempo: follow the production rate; slow down further when the input runs low
            // (a segment needs kStepNeed frames ahead), speed up (to at most real time) when
            // the buffer is above the target.
            const double lowAt = std::max(0.6 * m_target, 2.0 * kStepNeed);
            const double low = std::clamp((ahead - kStepNeed) / (lowAt - kStepNeed), 0.1, 1.0);
            const double high = std::clamp(fill / m_target, 1.0, 1.5);
            const double want = m_rate * low * high;
            // Hysteresis: stretch only when clearly behind, so a game that keeps up gets its
            // sound unchanged.
            if (!m_primed)
                m_stretching = false; // waiting for the target fill: start each run at tempo 1
            else if (!m_stretching && want < 0.9)
                m_stretching = true;
            else if (m_stretching && want > 0.98)
                m_stretching = false;
            double tempo = m_stretching ? std::clamp(want, 0.1, 1.0) : 1.0;
            if (m_smooth)
            {
                // claude-smoothaudio: once the game falls clearly behind (as before: wanted tempo
                // under 0.9), ease towards the wanted tempo instead of following it; the
                // low-buffer brake (under 30% of the target) still applies at once. Easing leaves
                // extra sound buffered once the game keeps up again; it is played up to 4% fast
                // (same pitch) until the buffer is back near the target, so the sound does not
                // stay behind the picture. Keeping up: tempo exactly 1, the input unchanged.
                const bool drain = m_rate >= 0.97 && fill > 1.3 * m_target;
                const double level = std::clamp(fill / m_target, 0.8, 1.5); // hold the buffer near the target
                const double wantEased = std::clamp(m_rate * level, 0.1, drain ? 1.04 : 1.0);
                if (!m_primed)
                    m_smoothActive = false;
                else if (!m_smoothActive && (wantEased < 0.9 || drain))
                    m_smoothActive = true;
                if (m_smoothActive)
                {
                    const double maxStep = m_slew * static_cast<double>(frames) / 48000.0;
                    m_eased += std::clamp(wantEased - m_eased, -maxStep, maxStep);
                    const double brakeAt = std::max(0.3 * m_target, 2.0 * kStepNeed);
                    const double brake = std::clamp((ahead - kStepNeed) / (brakeAt - kStepNeed), 0.1, 1.0);
                    tempo = std::clamp(m_eased * brake, 0.1, 1.04);
                    if (!drain && wantEased >= 0.98 && std::fabs(m_eased - 1.0) < 0.005)
                        m_smoothActive = false;
                }
                if (!m_smoothActive)
                {
                    m_eased = 1.0;
                    tempo = 1.0;
                }
            }
            m_tempo = tempo;

            while (m_out.size() - m_outHead < static_cast<size_t>(frames) * 2u)
            {
                if (!m_primed)
                {
                    if (inFrames() - m_inPos < m_target)
                        break;
                    prime();
                }
                if (inFrames() - std::floor(m_inPos) < kStepNeed)
                {
                    m_primed = false; // ran dry: wait for the target fill again
                    ++m_underruns;
                    break;
                }
                step(tempo);
            }

            const size_t have = std::min<size_t>(m_out.size() - m_outHead, static_cast<size_t>(frames) * 2u);
            for (size_t i = 0; i < have; ++i)
                out[i] = m_out[m_outHead + i];
            m_outHead += have;
            if (have >= 2u)
            {
                m_last[0] = out[have - 2u];
                m_last[1] = out[have - 1u];
            }
            for (size_t i = have; i < static_cast<size_t>(frames) * 2u; i += 2u)
            {
                // Nothing to play: fade out from the last sample.
                m_last[0] = static_cast<int16_t>(m_last[0] * 31 / 32);
                m_last[1] = static_cast<int16_t>(m_last[1] * 31 / 32);
                out[i] = m_last[0];
                out[i + 1u] = m_last[1];
                ++m_silentFrames;
            }
            compact();
            report(frames);
        }

        double tempo() const { return m_tempo; }
        uint64_t underruns() const { return m_underruns; }
        uint64_t silentFrames() const { return m_silentFrames; }
        uint64_t jumps() const { return m_jumps; }

    private:
        double inFrames() const { return static_cast<double>(m_in.size() / 2u); }

        // Starts at the current input position: the overlap region becomes the first crossfade
        // tail, so the first output frame is the input frame at m_inPos.
        void prime()
        {
            const size_t p = static_cast<size_t>(m_inPos);
            m_inPos = static_cast<double>(p);
            for (uint32_t i = 0; i < kOverlap * 2u; ++i)
                m_mid[i] = m_in[p * 2u + i];
            m_primed = true;
        }

        uint32_t bestOffset(size_t p)
        {
            // Mono correlation of the tail with each candidate start, normalised by the
            // candidate's energy.
            m_mono.resize(kSeek + kOverlap);
            for (uint32_t i = 0; i < kSeek + kOverlap; ++i)
                m_mono[i] = static_cast<float>(m_in[(p + i) * 2u]) + static_cast<float>(m_in[(p + i) * 2u + 1u]);
            float midMono[kOverlap];
            for (uint32_t i = 0; i < kOverlap; ++i)
            {
                // Weight the middle of the overlap most (a smooth join matters there).
                const float w = static_cast<float>(i) * static_cast<float>(kOverlap - i);
                midMono[i] = w * (static_cast<float>(m_mid[i * 2u]) + static_cast<float>(m_mid[i * 2u + 1u]));
            }
            uint32_t best = 0u;
            double bestScore = -1e300;
            for (uint32_t k = 0; k < kSeek; ++k)
            {
                float c = 0.0f, e = 0.0f;
                const float *s = m_mono.data() + k;
                for (uint32_t i = 0; i < kOverlap; ++i)
                {
                    c += midMono[i] * s[i];
                    e += s[i] * s[i];
                }
                const double score = c / std::sqrt(static_cast<double>(e) + 1e-3);
                if (score > bestScore)
                {
                    bestScore = score;
                    best = k;
                }
            }
            return best;
        }

        void step(double tempo)
        {
            const size_t p = static_cast<size_t>(m_inPos);
            const uint32_t k = tempo != 1.0 ? bestOffset(p) : 0u; // claude-smoothaudio: also above 1
            const int16_t *src = m_in.data() + (p + k) * 2u;
            for (uint32_t i = 0; i < kOverlap; ++i)
            {
                const float w = static_cast<float>(i) / kOverlap;
                for (uint32_t ch = 0; ch < 2u; ++ch)
                {
                    const float a = m_mid[i * 2u + ch], b = src[i * 2u + ch];
                    const float v = a + (b - a) * w;
                    m_out.push_back(static_cast<int16_t>(std::clamp(std::lround(v), -32768l, 32767l)));
                }
            }
            m_out.insert(m_out.end(), src + kOverlap * 2u, src + (kSeq - kOverlap) * 2u);
            for (uint32_t i = 0; i < kOverlap * 2u; ++i)
                m_mid[i] = src[(kSeq - kOverlap) * 2u + i];
            m_inPos += tempo == 1.0 ? static_cast<double>(kSeq - kOverlap) : tempo * (kSeq - kOverlap);
            ++m_steps;
        }

        void compact()
        {
            const size_t drop = static_cast<size_t>(m_inPos);
            if (drop > 16384u)
            {
                m_in.erase(m_in.begin(), m_in.begin() + drop * 2u);
                m_inPos -= static_cast<double>(drop);
            }
            if (m_outHead > 16384u)
            {
                m_out.erase(m_out.begin(), m_out.begin() + m_outHead);
                m_outHead = 0u;
            }
        }

        void report(uint32_t frames)
        {
            if (!m_stats)
                return;
            m_statFrames += frames;
            m_tempoSum += m_tempo * frames;
            if (m_statFrames < 48000u * 2u)
                return;
            std::fprintf(stderr, "[audio] rate %.2f tempo avg %.2f fill %.0f ms underruns %llu silent %.0f ms jumps %llu\n",
                         m_rate, m_tempoSum / m_statFrames, (inFrames() - m_inPos) / 48.0,
                         static_cast<unsigned long long>(m_underruns), m_silentFrames / 48.0,
                         static_cast<unsigned long long>(m_jumps));
            m_statFrames = 0u;
            m_tempoSum = 0.0;
        }

        std::vector<int16_t> m_in;  // input frames from m_inPos on (and a little before)
        double m_inPos = 0.0;       // next segment's nominal start (input frames)
        bool m_primed = false;
        bool m_stretching = false;
        std::vector<int16_t> m_mid; // tail of the previous segment (kOverlap frames)
        std::vector<int16_t> m_out; // stretched frames not yet played
        size_t m_outHead = 0u;
        std::vector<float> m_mono;
        double m_rate = 1.0, m_tempo = 1.0, m_target = 0.0, m_max = 0.0;
        bool m_smooth = true, m_smoothActive = false; // claude-smoothaudio
        double m_rateSec = 1.5, m_slew = 0.5, m_eased = 1.0;
        uint64_t m_pushed = 0u;
        int16_t m_last[2] = {0, 0};
        bool m_stats = false;
        uint64_t m_underruns = 0u, m_jumps = 0u, m_steps = 0u, m_silentFrames = 0u, m_statFrames = 0u;
        double m_tempoSum = 0.0;
    };
}
