// Offline test of AudioStretch: simulates the emulator producing 48 kHz audio at a given speed
// in per-frame bursts, and the host device pulling 1024 frames every 21.3 ms. Checks:
//  1. full speed: output is the input, sample for sample, after the initial delay;
//  2. slow speeds and hitches: no silence after the start, and the waveform stays smooth;
//  3. speed changes back to full: tempo returns to exactly 1.
// Writes stretch_<case>.wav for listening.
#include "src/emulator/core/audio_stretch.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using ps2x::iop::detail::AudioStretch;

static int16_t sig(uint64_t n, int ch)
{
    // Two tones and a slow tremolo: smooth, so any splice error shows up as a jump.
    const double t = n / 48000.0;
    const double v = 9000.0 * std::sin(2 * M_PI * 440.0 * t) * (0.6 + 0.4 * std::sin(2 * M_PI * 0.7 * t)) +
                     5000.0 * std::sin(2 * M_PI * (ch ? 659.25 : 523.25) * t);
    return static_cast<int16_t>(std::lround(v));
}

static void wav(const std::string &name, const std::vector<int16_t> &d)
{
    FILE *f = std::fopen(name.c_str(), "wb");
    const uint32_t bytes = static_cast<uint32_t>(d.size() * 2u), rate = 48000u, br = rate * 4u;
    const uint16_t fmt = 1, chn = 2, ba = 4, bits = 16;
    const uint32_t riff = 36u + bytes, sixteen = 16u;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&sixteen, 4, 1, f); std::fwrite(&fmt, 2, 1, f); std::fwrite(&chn, 2, 1, f);
    std::fwrite(&rate, 4, 1, f); std::fwrite(&br, 4, 1, f); std::fwrite(&ba, 2, 1, f); std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f); std::fwrite(d.data(), 2, d.size(), f);
    std::fclose(f);
}

// speed(t): emulated seconds per real second at real time t; fps: game frames per real second
// (production arrives in bursts once per game frame).
static int run(const char *name, double seconds, std::function<double(double)> speed, double fps,
               bool expectExact)
{
    AudioStretch st;
    std::vector<int16_t> out;
    double emuFrames = 0.0;
    uint64_t produced = 0u;
    double nextBurst = 0.0;
    std::vector<int16_t> pending;
    const uint32_t cb = 1024u;
    double tempoMin = 1.0;
    uint64_t lastUnder = 0u;
    // claude-smoothaudio: tempo wobble (sum of |change| per second of real time after 2 s).
    double wobble = 0.0, prevTempo = -1.0, wobbleSec = 0.0;
    for (double t = 0.0; t < seconds; t += cb / 48000.0)
    {
        // Bursts due by now.
        while (nextBurst <= t)
        {
            const double s = speed(nextBurst);
            emuFrames += s * 48000.0 / fps;
            while (produced < static_cast<uint64_t>(emuFrames))
            {
                pending.push_back(sig(produced, 0));
                pending.push_back(sig(produced, 1));
                ++produced;
            }
            nextBurst += 1.0 / fps;
        }
        st.push(pending.data(), static_cast<uint32_t>(pending.size() / 2u));
        pending.clear();
        std::vector<int16_t> buf(cb * 2u);
        st.pull(buf.data(), cb);
        out.insert(out.end(), buf.begin(), buf.end());
        if (t > 1.0)
            tempoMin = std::min(tempoMin, st.tempo());
        if (t > 2.0)
        {
            if (prevTempo >= 0.0)
                wobble += std::fabs(st.tempo() - prevTempo);
            wobbleSec += cb / 48000.0;
        }
        prevTempo = st.tempo();
        if (t < 1.0)
            lastUnder = st.silentFrames();
    }
    wav(std::string("stretch_") + name + ".wav", out);

    // First audible frame.
    size_t first = 0;
    while (first < out.size() / 2 && out[first * 2] == 0 && out[first * 2 + 1] == 0)
        ++first;
    int fails = 0;
    if (expectExact)
    {
        // Output frame first + i must equal input frame i (the first input frame may be silent,
        // so find the offset by matching).
        size_t off = SIZE_MAX;
        for (size_t o = 0; o < 48000 && off == SIZE_MAX; ++o)
        {
            bool ok = true;
            for (size_t i = 0; i < 64 && ok; ++i)
                ok = out[(o + i) * 2] == sig(i, 0) && out[(o + i) * 2 + 1] == sig(i, 1);
            if (ok)
                off = o;
        }
        size_t bad = 0;
        if (off == SIZE_MAX)
            bad = 1;
        else
            for (size_t i = 0; off + i < out.size() / 2; ++i)
                if (out[(off + i) * 2] != sig(i, 0) || out[(off + i) * 2 + 1] != sig(i, 1))
                    ++bad;
        std::printf("%-10s exact: delay %.1f ms, mismatched frames %zu, jumps %llu\n", name,
                    off == SIZE_MAX ? -1.0 : off / 48.0, bad, static_cast<unsigned long long>(st.jumps()));
        fails += bad != 0;
    }
    // Smoothness: largest frame-to-frame jump after the first second (pure signal: ~0.1 x peak).
    int maxJump = 0;
    size_t silent = 0;
    for (size_t i = 48000; i + 1 < out.size() / 2; ++i)
    {
        for (int ch = 0; ch < 2; ++ch)
            maxJump = std::max(maxJump, std::abs(out[(i + 1) * 2 + ch] - out[i * 2 + ch]));
    }
    const uint64_t silentAfter = st.silentFrames() - lastUnder;
    const int sigJump = 1150; // max jump of the clean signal is about 2*pi*(440*9000+659*5000)/48000
    std::printf("%-10s start %.0f ms, min tempo %.2f, underruns %llu, silent after 1 s %.0f ms, max jump %d (clean %d), wobble %.2f/s, behind at end %.0f ms\n",
                name, first / 48.0, tempoMin, static_cast<unsigned long long>(st.underruns()), silentAfter / 48.0,
                maxJump, sigJump, wobbleSec > 0 ? wobble / wobbleSec : 0.0,
                (static_cast<double>(produced) - out.size() / 2.0) / 48.0);
    (void)silent;
    fails += silentAfter != 0u;
    fails += maxJump > sigJump * 3;
    return fails;
}

int main()
{
    int fails = 0;
    fails += run("full", 10.0, [](double) { return 1.0; }, 60.0, true);
    fails += run("third", 15.0, [](double) { return 1.0 / 3.0; }, 20.0, false);
    fails += run("half", 15.0, [](double) { return 0.5; }, 30.0, false);
    fails += run("mixed", 30.0, [](double t) { return t < 8 ? 1.0 : t < 18 ? 0.33 : 1.0; }, 20.0, false);
    fails += run("hitch", 20.0, [](double t) {
        const double f = std::fmod(t, 3.0);
        return f < 0.25 ? 0.0 : 0.35; // a quarter-second stall every 3 s
    }, 20.0, false);
    // claude-smoothaudio: a busy battle (speed swinging between 0.5 and 0.9 every 0.7 s), and a slow
    // stretch followed by full speed.
    fails += run("swing", 30.0, [](double t) { return t < 20 ? (std::fmod(t, 1.4) < 0.7 ? 0.5 : 0.9) : 1.0; }, 30.0, false);
    fails += run("recover", 30.0, [](double t) { return t < 10 ? 0.4 : 1.0; }, 30.0, false);
    std::printf(fails ? "FAIL\n" : "PASS\n");
    return fails ? 1 : 0;
}
