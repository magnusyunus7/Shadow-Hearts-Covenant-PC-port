# patch_study.py <in vu_core.cpp> <out vu_core.cpp>: adds the run-to-run dependency study
# (PS2X_VU1_PAR_STUDY=1, off by default) to claude-kickbulk's vu_core.cpp.
#
# At every MSCAL (VU1, real run) the program also runs three times on a shadow interpreter, from the
# inputs a second VU1 thread would have if it started this run while the previous one was still
# running: the previous run's starting registers ("regs"), memory without the previous run's writes
# ("mem", the VIF's writes kept), and both. GS packets are hashed and dropped. Each result is
# compared with the real run (registers and bytes a shadow did not touch count as the real start
# values). Every 20000 runs a summary goes to the log: how many runs would have computed something
# different, through which channel, which registers, and for which program pairs.
import sys
from pathlib import Path

src, dst = sys.argv[1], sys.argv[2]
s = Path(src).read_text(encoding='utf-8')


def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:80], s.count(old))
    s = s.replace(old, new)


sub('''    thread_local VerifyStats t_verifyStats;
''', '''    thread_local VerifyStats t_verifyStats;

    // claude-vu1par: run-to-run dependency study (see patch_study.py).
    bool parStudyActive()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_VU1_PAR_STUDY");
            const bool enabled = v && *v && *v != '0';
            if (enabled)
                std::fprintf(stderr, "[vu1par] study on: every VU1 run also runs from the previous run's inputs\\n");
            return enabled;
        }();
        return on;
    }
    struct ParStudy
    {
        bool have = false;
        uint32_t prevPc = 0;
        VU1State startState{};
        std::vector<uint8_t> start, end;
        uint64_t runs = 0, depRegs = 0, depMem = 0, depBoth = 0, depGif = 0, sameProgram = 0, sameProgramDep = 0;
        std::map<std::pair<uint32_t, uint32_t>, std::array<uint64_t, 4>> pairs; // n, regs, mem, both
        std::map<std::string, uint64_t> fields;                                // per field, "both" run
    };
    thread_local ParStudy t_parStudy;
''')

sub('''    t_aotFresh = m_unit == Unit::VU1;
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && vu1AotVerifyActive() && vuData &&''', '''    t_aotFresh = m_unit == Unit::VU1;
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && parStudyActive() && vuData &&
        dataSize == PS2_VU1_DATA_SIZE && codeSize == PS2_VU1_CODE_SIZE)
    {
        auto &ps = t_parStudy;
        static thread_local std::unique_ptr<VU1Interpreter> shadow;
        static thread_local std::vector<uint8_t> realData, staleData, work;
        if (!shadow)
            shadow = std::make_unique<VU1Interpreter>(Unit::VU1);
        const VU1State realInit = m_state;
        const uint64_t inputCycle = m_cycle;
        realData.assign(vuData, vuData + dataSize);

        struct Shadow { VU1State state; std::vector<uint8_t> data; uint64_t kicks; };
        auto shadowRun = [&](const VU1State &init, const std::vector<uint8_t> &data)
        {
            Shadow r{};
            work = data;
            shadow->m_state = init;
            shadow->m_cycle = inputCycle;
            r.kicks = 14695981039346656037ull;
            t_kickHash = &r.kicks;
            t_kickDiscard = true;
            t_shadowGeneration = memory->getVU1CodeGeneration() + 1u;
            shadow->execute(vuCode, codeSize, work.data(), dataSize, gs, nullptr, startPC, top, itop, maxCycles);
            t_kickDiscard = false;
            t_kickHash = nullptr;
            t_shadowGeneration = 0;
            r.state = shadow->m_state;
            r.data = work;
            return r;
        };
        Shadow sRegs{}, sMem{}, sBoth{};
        VU1State staleInit{};
        const bool tested = ps.have;
        if (tested)
        {
            staleData = realData;
            for (uint32_t j = 0; j < dataSize; ++j)
                if (ps.end[j] != ps.start[j] && realData[j] == ps.end[j])
                    staleData[j] = ps.start[j];
            staleInit = ps.startState;
            sRegs = shadowRun(staleInit, realData);
            sMem = shadowRun(realInit, staleData);
            sBoth = shadowRun(staleInit, staleData);
        }

        uint64_t realKicks = 14695981039346656037ull;
        t_kickHash = &realKicks;
        t_aotFresh = true;
        run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
        t_kickHash = nullptr;

        if (tested)
        {
            struct F { char name[8]; size_t off, size; };
            static const std::vector<F> fs = []
            {
                std::vector<F> f;
                for (int r = 0; r < 32; ++r) { F x{}; std::snprintf(x.name, 8, "vf%d", r); x.off = offsetof(VU1State, vf) + r * 16u; x.size = 16u; f.push_back(x); }
                for (int r = 0; r < 16; ++r) { F x{}; std::snprintf(x.name, 8, "vi%d", r); x.off = offsetof(VU1State, vi) + r * 4u; x.size = 4u; f.push_back(x); }
                const std::pair<const char *, size_t> rest[] = {{"acc", offsetof(VU1State, acc)}, {"q", offsetof(VU1State, q)},
                    {"p", offsetof(VU1State, p)}, {"i", offsetof(VU1State, i)}, {"r", offsetof(VU1State, r)},
                    {"mac", offsetof(VU1State, mac)}, {"clip", offsetof(VU1State, clip)}, {"status", offsetof(VU1State, status)}};
                for (const auto &[n, o] : rest) { F x{}; std::snprintf(x.name, 8, "%s", n); x.off = o; x.size = std::strcmp(n, "acc") == 0 ? 16u : 4u; f.push_back(x); }
                return f;
            }();
            const VU1State &real = m_state;
            // Differences of one shadow run against the real one; names into *why when given.
            auto differs = [&](Shadow &sh, const VU1State &shInit, const std::vector<uint8_t> &shData,
                               std::vector<std::string> *why)
            {
                bool any = false;
                for (const F &f : fs)
                {
                    auto *a = reinterpret_cast<uint8_t *>(&sh.state) + f.off;
                    if (std::memcmp(a, reinterpret_cast<const uint8_t *>(&shInit) + f.off, f.size) == 0)
                        std::memcpy(a, reinterpret_cast<const uint8_t *>(&realInit) + f.off, f.size);
                    if (std::memcmp(a, reinterpret_cast<const uint8_t *>(&real) + f.off, f.size) != 0)
                    {
                        any = true;
                        if (why)
                            why->push_back(f.name);
                    }
                }
                bool dataDiff = false;
                for (uint32_t j = 0; j < dataSize; ++j)
                {
                    const uint8_t v = sh.data[j] == shData[j] ? realData[j] : sh.data[j];
                    if (v != vuData[j])
                    {
                        dataDiff = true;
                        break;
                    }
                }
                if (dataDiff)
                {
                    any = true;
                    if (why)
                        why->push_back("data");
                }
                if (sh.kicks != realKicks)
                {
                    any = true;
                    if (why)
                        why->push_back("gif");
                }
                return any;
            };
            std::vector<std::string> why;
            const bool dR = differs(sRegs, staleInit, realData, nullptr);
            const bool dM = differs(sMem, realInit, staleData, nullptr);
            const bool dB = differs(sBoth, staleInit, staleData, &why);
            ++ps.runs;
            ps.depRegs += dR;
            ps.depMem += dM;
            ps.depBoth += dB;
            ps.depGif += std::find(why.begin(), why.end(), std::string("gif")) != why.end();
            if (ps.prevPc == startPC)
            {
                ++ps.sameProgram;
                ps.sameProgramDep += dB;
            }
            auto &pc = ps.pairs[{ps.prevPc, startPC}];
            ++pc[0];
            pc[1] += dR;
            pc[2] += dM;
            pc[3] += dB;
            for (const std::string &w : why)
                ++ps.fields[w];
            if ((ps.runs % 20000u) == 0u)
            {
                std::fprintf(stderr, "[vu1par] runs=%llu dependent: regs=%llu mem=%llu both=%llu (gif %llu); same program twice: %llu, dependent %llu\\n",
                             (unsigned long long)ps.runs, (unsigned long long)ps.depRegs, (unsigned long long)ps.depMem,
                             (unsigned long long)ps.depBoth, (unsigned long long)ps.depGif,
                             (unsigned long long)ps.sameProgram, (unsigned long long)ps.sameProgramDep);
                std::vector<std::pair<uint64_t, std::pair<uint32_t, uint32_t>>> top;
                for (const auto &[k, v] : ps.pairs)
                    top.push_back({v[0], k});
                std::sort(top.rbegin(), top.rend());
                for (size_t t = 0; t < top.size() && t < 12; ++t)
                {
                    const auto &v = ps.pairs[top[t].second];
                    std::fprintf(stderr, "[vu1par]   %04x->%04x n=%llu regs=%llu mem=%llu both=%llu\\n", top[t].second.first,
                                 top[t].second.second, (unsigned long long)v[0], (unsigned long long)v[1],
                                 (unsigned long long)v[2], (unsigned long long)v[3]);
                }
                std::string line;
                std::vector<std::pair<uint64_t, std::string>> fl;
                for (const auto &[k, v] : ps.fields)
                    fl.push_back({v, k});
                std::sort(fl.rbegin(), fl.rend());
                for (size_t t = 0; t < fl.size() && t < 24; ++t)
                    line += " " + fl[t].second + "=" + std::to_string(fl[t].first);
                std::fprintf(stderr, "[vu1par]   differing:%s\\n", line.c_str());
            }
        }
        ps.have = true;
        ps.prevPc = startPC;
        ps.startState = realInit;
        ps.start = realData;
        ps.end.assign(vuData, vuData + dataSize);
        return;
    }
    if (m_unit == Unit::VU1 && memory && !t_kickDiscard && vu1AotVerifyActive() && vuData &&''')

sub('''    m_state.top = top;
    m_state.itop = itop;
    m_state.stoppedByD = false;
    m_state.stoppedByT = false;
    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
}''', '''    m_state.top = top;
    m_state.itop = itop;
    m_state.stoppedByD = false;
    m_state.stoppedByT = false;
    run(vuCode, codeSize, vuData, dataSize, gs, memory, maxCycles);
    if (m_unit == Unit::VU1 && !t_kickDiscard && parStudyActive() && t_parStudy.have && vuData &&
        dataSize == PS2_VU1_DATA_SIZE)
        t_parStudy.end.assign(vuData, vuData + dataSize); // the previous run's memory as it ended
}''')

for inc in ('#include <map>', '#include <array>', '#include <string>', '#include <algorithm>'):
    if inc not in s:
        s = inc + '\n' + s
Path(dst).write_text(s, encoding='utf-8')
print('patched')
