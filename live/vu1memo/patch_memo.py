# patch_memo.py <in vu_core.cpp> <out vu_core.cpp>: VU1 repeat study (PS2X_VU1_MEMO_STUDY=1, off by
# default) on claude-kickbulk's vu_core.cpp. Study only, changes nothing the game sees.
#
# At every MSCAL the full input of the run is hashed: entry PC, TOP/ITOP, cycle budget, code
# generation, every architectural register (VF, VI, ACC, Q, P, I, R, MAC, CLIP, status) and all
# 16 KiB of VU1 data memory. A run whose hash was already seen in the previous one or two frames
# (g_ps2xFrameNo) is an exact repeat: the same program on the same input, so it would produce the
# same GS packets, memory and registers again. Every 20000 runs the log gets the repeat rates,
# overall and per entry PC, and the rate when registers are left out of the hash.
import sys
from pathlib import Path

src, dst = sys.argv[1], sys.argv[2]
s = Path(src).read_text(encoding='utf-8')


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:80], s.count(old))
    s = s.replace(old, new)


sub('''    thread_local VerifyStats t_verifyStats;
''', '''    thread_local VerifyStats t_verifyStats;

    // claude-vu1memo: repeat study (see patch_memo.py).
    bool memoStudyActive()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_VU1_MEMO_STUDY");
            const bool enabled = v && *v && *v != '0';
            if (enabled)
                std::fprintf(stderr, "[vu1memo] study on: counting VU1 runs whose whole input repeats\\n");
            return enabled;
        }();
        return on;
    }
    inline uint64_t memoMix(uint64_t h, uint64_t v)
    {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return h * 0xFF51AFD7ED558CCDull;
    }
    inline uint64_t memoHashBytes(uint64_t h, const void *p, size_t n)
    {
        const auto *b = static_cast<const uint8_t *>(p);
        uint64_t a0 = h, a1 = h ^ 0x1234567ull, a2 = h ^ 0xABCDEFull, a3 = h ^ 0x55AA55AAull;
        size_t i = 0;
        for (; i + 32 <= n; i += 32)
        {
            uint64_t w[4];
            std::memcpy(w, b + i, 32);
            a0 = (a0 ^ w[0]) * 0x9E3779B97F4A7C15ull;
            a1 = (a1 ^ w[1]) * 0xC2B2AE3D27D4EB4Full;
            a2 = (a2 ^ w[2]) * 0x165667B19E3779F9ull;
            a3 = (a3 ^ w[3]) * 0x27D4EB2F165667C5ull;
            a0 ^= a0 >> 29; a1 ^= a1 >> 31; a2 ^= a2 >> 27; a3 ^= a3 >> 33;
        }
        for (; i < n; ++i)
            a0 = (a0 ^ b[i]) * 0x100000001B3ull;
        return memoMix(memoMix(memoMix(a0, a1), a2), a3);
    }
    struct MemoStudy
    {
        uint32_t frame = 0;
        std::unordered_set<uint64_t> cur, prev1, prev2, curData, prevData;
        uint64_t runs = 0, hitPrev1 = 0, hitPrev12 = 0, hitSameFrame = 0, hitDataOnly = 0, frames = 0;
        std::map<uint32_t, std::array<uint64_t, 3>> byPc; // runs, hits (prev 1-2 frames), data-only hits
    };
    thread_local MemoStudy t_memo;
    void memoStudyNote(uint32_t startPC, uint32_t top, uint32_t itop, uint32_t maxCycles, uint64_t codeGeneration,
                       const VU1State &st, const uint8_t *data, uint32_t dataSize)
    {
        auto &m = t_memo;
        const uint32_t frame = g_ps2xFrameNo;
        if (frame != m.frame)
        {
            m.prev2.swap(m.prev1);
            m.prev1.swap(m.cur);
            m.cur.clear();
            m.prevData.swap(m.curData);
            m.curData.clear();
            m.frame = frame;
            ++m.frames;
        }
        uint64_t key = memoMix(memoMix(memoMix(memoMix(memoMix(1469598103934665603ull, startPC), top), itop), maxCycles),
                               codeGeneration);
        const uint64_t dataKey = memoHashBytes(key, data, dataSize);
        uint64_t h = dataKey;
        h = memoHashBytes(h, st.vf, sizeof(st.vf));
        h = memoHashBytes(h, st.vi, sizeof(st.vi));
        h = memoHashBytes(h, st.acc, sizeof(st.acc));
        const uint32_t rest[] = {std::bit_cast<uint32_t>(st.q), std::bit_cast<uint32_t>(st.p),
                                 std::bit_cast<uint32_t>(st.i), st.r, st.mac, st.clip, st.status};
        h = memoHashBytes(h, rest, sizeof(rest));
        const bool same = m.cur.count(h) != 0;
        const bool p1 = m.prev1.count(h) != 0;
        const bool p12 = p1 || m.prev2.count(h) != 0;
        const bool dOnly = m.prevData.count(dataKey) != 0;
        m.cur.insert(h);
        m.curData.insert(dataKey);
        ++m.runs;
        m.hitSameFrame += same;
        m.hitPrev1 += p1;
        m.hitPrev12 += p12;
        m.hitDataOnly += dOnly;
        auto &e = m.byPc[startPC];
        ++e[0];
        e[1] += p12;
        e[2] += dOnly;
        if ((m.runs % 20000u) == 0u)
        {
            std::fprintf(stderr, "[vu1memo] runs=%llu frames=%llu repeats: previous frame %.1f%%, previous 2 frames %.1f%%, same frame %.1f%%; memory only (previous frame) %.1f%%\\n",
                         (unsigned long long)m.runs, (unsigned long long)m.frames, 100.0 * m.hitPrev1 / m.runs,
                         100.0 * m.hitPrev12 / m.runs, 100.0 * m.hitSameFrame / m.runs, 100.0 * m.hitDataOnly / m.runs);
            std::vector<std::pair<uint64_t, uint32_t>> top8;
            for (const auto &[pc, v] : m.byPc)
                top8.push_back({v[0], pc});
            std::sort(top8.rbegin(), top8.rend());
            for (size_t t = 0; t < top8.size() && t < 8; ++t)
            {
                const auto &v = m.byPc[top8[t].second];
                std::fprintf(stderr, "[vu1memo]   entry %04x runs=%llu repeats %.1f%% memory-only %.1f%%\\n", top8[t].second,
                             (unsigned long long)v[0], 100.0 * v[1] / v[0], 100.0 * v[2] / v[0]);
            }
        }
    }
''')

sub('''    t_aotFresh = m_unit == Unit::VU1;
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && vu1AotVerifyActive() && vuData &&''', '''    t_aotFresh = m_unit == Unit::VU1;
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && memoStudyActive() && vuData &&
        dataSize == PS2_VU1_DATA_SIZE)
        memoStudyNote(startPC, top, itop, maxCycles, memory->getVU1CodeGeneration(), m_state, vuData, dataSize);
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && vu1AotVerifyActive() && vuData &&''')

for inc in ('#include <map>', '#include <array>', '#include <unordered_set>', '#include <vector>'):
    if inc not in s:
        s = inc + '\n' + s
Path(dst).write_text(s, encoding='utf-8')
print('patched')
