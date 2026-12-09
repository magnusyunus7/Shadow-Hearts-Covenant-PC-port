# Patches src/emulator/core/audio_stretch.h (copied from claude-iopscan) for a steadier music tempo
# when the game runs slower than real time (PS2X_AUDIO_SMOOTH, default on).
#
# The user's complaint after the darkbat build: busy scenes slow down, and the music speeds up and
# slows down with them. The stretcher set its tempo on every host pull (about 10 ms) from the
# production rate averaged over 0.25 s, times a "low buffer" factor, and snapped back to exactly 1
# as soon as the rate passed 0.98. In bench battles the tempo swung between about 0.6 and 0.95
# from one 2 s report to the next.
#
# Now, once the game falls clearly behind (wanted tempo under 0.9, as before):
# * the production rate is averaged over 1.5 s (PS2X_AUDIO_SMOOTH_SEC);
# * the tempo moves towards what it wants by at most 0.5 per second (PS2X_AUDIO_SMOOTH_SLEW), down
#   and up, including the way back to 1, so the music eases instead of jumping;
# * the default buffer target is 250 ms instead of 150, and the overflow limit 4 targets instead of
#   2.5, to absorb the slower reaction (PS2X_AUDIO_TARGET_MS still sets the target);
# * once the game keeps up again, extra buffered sound plays up to 4% fast (same pitch) until the
#   buffer is back near the target, so the sound does not stay behind the picture;
# * the low-buffer brake only acts when less than 30% of the target is left (was 60%), and then at
#   once, so the sound still never runs dry.
# * the wanted tempo is the production rate times the buffer level (fill / target, 0.8 to 1.5), so
#   the buffer is held near the target and the brake rarely acts.
# Offline (test_stretch.cpp, tempo change summed per second): a battle-like swing between 0.5 and
# 0.9 speed 3.32 -> 0.37, constant third and half speed 1.63/1.65 -> 0.55/0.38, slow then full
# 0.39 -> 0.21; full speed still sample-exact, no underruns, no clicks.
# When the game keeps up, the output is still the input sample for sample (tempo exactly 1).
# PS2X_AUDIO_SMOOTH=0 = the old tempo control.
from pathlib import Path

here = Path(__file__).resolve().parent
p = here / 'src' / 'emulator' / 'core' / 'audio_stretch.h'
src = p.read_text(encoding='utf-8')
assert 'claude-smoothaudio' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''            const char *t = std::getenv("PS2X_AUDIO_TARGET_MS");
            const int ms = t ? std::atoi(t) : 150;''',
    '''            // claude-smoothaudio: steadier tempo (see patch_smooth.py).
            const char *sm = std::getenv("PS2X_AUDIO_SMOOTH");
            m_smooth = !(sm && sm[0] == '0');
            if (const char *s = std::getenv("PS2X_AUDIO_SMOOTH_SEC"); s && *s)
                m_rateSec = std::clamp(std::atof(s), 0.1, 10.0);
            else
                m_rateSec = m_smooth ? 1.5 : 0.25;
            if (const char *s = std::getenv("PS2X_AUDIO_SMOOTH_SLEW"); s && *s)
                m_slew = std::clamp(std::atof(s), 0.01, 100.0);
            if (m_smooth)
                std::fprintf(stderr, "[audio] smooth tempo: rate over %.2f s, tempo changes at most %.2f per s (PS2X_AUDIO_SMOOTH=0 = old)\\n",
                             m_rateSec, m_slew);
            else
                std::fprintf(stderr, "[audio] old tempo control (PS2X_AUDIO_SMOOTH=0)\\n");
            const char *t = std::getenv("PS2X_AUDIO_TARGET_MS");
            const int ms = t ? std::atoi(t) : (m_smooth ? 250 : 150);''')

sub('''            const double a = 1.0 - std::exp(-static_cast<double>(frames) / (48000.0 * 0.25));''',
    '''            const double a = 1.0 - std::exp(-static_cast<double>(frames) / (48000.0 * m_rateSec));''')

sub('''            const double tempo = m_stretching ? std::clamp(want, 0.1, 1.0) : 1.0;
            m_tempo = tempo;''',
    '''            double tempo = m_stretching ? std::clamp(want, 0.1, 1.0) : 1.0;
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
            m_tempo = tempo;''')

# WSOLA offset search for tempo above 1 too (only the smooth tempo's drain goes above 1).
sub('''            const uint32_t k = tempo < 1.0 ? bestOffset(p) : 0u;''',
    '''            const uint32_t k = tempo != 1.0 ? bestOffset(p) : 0u; // claude-smoothaudio: also above 1''')

sub('''        double m_rate = 1.0, m_tempo = 1.0, m_target = 0.0, m_max = 0.0;''',
    '''        double m_rate = 1.0, m_tempo = 1.0, m_target = 0.0, m_max = 0.0;
        bool m_smooth = true, m_smoothActive = false; // claude-smoothaudio
        double m_rateSec = 1.5, m_slew = 0.5, m_eased = 1.0;''')

# A larger overflow margin while smoothing (the eased tempo lets more sound build up before it drains).
sub('''            m_max = m_target * 2.5;''',
    '''            m_max = m_target * (m_smooth ? 4.0 : 2.5); // claude-smoothaudio: more room while easing''')

p.write_text(src, encoding='utf-8')
print('patched', p)
