# patch_vu16.py: claude-vu1mt's vu_core.cpp, with more VU1 drawing programs allowed on the helper threads.
# PS2X_VU1_PAR_KEYS = comma-separated program keys (hex) to add; default the two that take most VU1 time in
# the slow forest/street areas (SM_30/31, RO_15, SK_*); "none" = only the vu1mt pair, as before.
from pathlib import Path
here = Path(__file__).resolve().parent
src = (here.parent / 'claude-vu1mt' / 'vu_core.cpp').read_text(encoding='utf-8')
old = '''        default:
            return Kind::Serial;
        }
    }

    void runSlot(Slot &s, VU1Interpreter &vu)'''
new = '''        default:
            return extraDraw(key) ? Kind::Draw : Kind::Serial;
        }
    }

    void runSlot(Slot &s, VU1Interpreter &vu)'''
assert src.count(old) == 1
src = src.replace(old, new)
old2 = '''    Kind kindOf(uint64_t key)
    {
        switch (key)'''
new2 = '''    // claude-vu16: more drawing programs from PS2X_VU1_PAR_KEYS.
    std::vector<uint64_t> extraKeysRead()
    {
        const char *v = std::getenv("PS2X_VU1_PAR_KEYS");
        std::string s = v ? v : "69ca7f8fcc218a84,e12ac94d257af736";
        std::vector<uint64_t> keys;
        if (s != "none")
        {
            size_t at = 0;
            while (at < s.size())
            {
                size_t end = s.find(',', at);
                if (end == std::string::npos)
                    end = s.size();
                const std::string t = s.substr(at, end - at);
                if (!t.empty())
                    keys.push_back(std::strtoull(t.c_str(), nullptr, 16));
                at = end + 1;
            }
        }
        std::fprintf(stderr, "[vu1-par] extra drawing programs on helpers: %s (PS2X_VU1_PAR_KEYS, none = as before)\\n",
                     keys.empty() ? "none" : s.c_str());
        return keys;
    }
    bool extraDraw(uint64_t key)
    {
        static const std::vector<uint64_t> keys = extraKeysRead();
        for (uint64_t k : keys)
            if (k == key)
                return true;
        return false;
    }

    Kind kindOf(uint64_t key)
    {
        switch (key)'''
assert src.count(old2) == 1
src = src.replace(old2, new2)
(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('patched')

# Check mode diagnosis: when a queued run's packets differ, say which of its inputs (registers, VU1 memory
# qwords) differed from the one-thread machine's at the moment it was queued.
src = (here / 'vu_core.cpp').read_text(encoding='utf-8')
a = '        Sink expected; // check mode\n'
assert src.count(a) == 1
src = src.replace(a, a + '        std::string inDiff; // check mode: inputs that differed from the one-thread machine\n        uint64_t batchPos = 0;\n')
a = '''            copyTouched();
            s.expected.clear();
            t_sink = &s.expected;'''
assert src.count(a) == 1
src = src.replace(a, '''            copyTouched();
            {
                std::string d;
                char t[48];
                const VU1State &x = s.state, &y = g->truth->state();
                for (int r = 1; r < 32; ++r)
                    if (std::memcmp(x.vf[r], y.vf[r], 16) != 0)
                    {
                        std::snprintf(t, sizeof(t), " vf%d", r);
                        d += t;
                    }
                for (int r = 1; r < 16; ++r)
                    if (x.vi[r] != y.vi[r])
                    {
                        std::snprintf(t, sizeof(t), " vi%d=%x/%x", r, (unsigned)x.vi[r], (unsigned)y.vi[r]);
                        d += t;
                    }
                if (std::memcmp(x.acc, y.acc, 16) != 0) d += " acc";
                if (std::memcmp(&x.q, &y.q, 4) != 0) d += " q";
                if (std::memcmp(&x.p, &y.p, 4) != 0) d += " p";
                if (std::memcmp(&x.i, &y.i, 4) != 0) d += " i";
                if (x.status != y.status) d += " status";
                if (x.mac != y.mac) d += " mac";
                if (x.clip != y.clip) d += " clip";
                uint32_t shown = 0, total = 0;
                for (uint32_t q = 0; q < PS2_VU1_DATA_SIZE / 16u; ++q)
                    if (std::memcmp(s.in + q * 16u, g->truthMem.data() + q * 16u, 16u) != 0)
                    {
                        ++total;
                        if (shown++ < 24u || (q > 0 && std::memcmp(s.in + (q - 1u) * 16u, g->truthMem.data() + (q - 1u) * 16u, 16u) == 0))
                        {
                            std::snprintf(t, sizeof(t), " m%03x", q);
                            d += t;
                        }
                    }
                std::snprintf(t, sizeof(t), " (%u qwords)", total);
                d += t;
                s.inDiff = d;
                s.batchPos = n - g->first;
            }
            s.expected.clear();
            t_sink = &s.expected;''')
a = '''                         a.bytes.size(), b.bytes.size(), off);
    }'''
assert src.count(a) == 1
src = src.replace(a, '''                         a.bytes.size(), b.bytes.size(), off);
        if (g->checkBad <= 40u)
            std::fprintf(stderr, "[vu1-par] CHECK: run %llu was #%llu after the last barrier; inputs that differ:%s\\n",
                         static_cast<unsigned long long>(s.number), static_cast<unsigned long long>(s.batchPos), s.inDiff.c_str());
    }''')
(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('diag added')
src = (here / 'vu_core.cpp').read_text(encoding='utf-8')
a = '''        if (sameKicks(a, b, off))
            return;
        ++g->checkBad;'''
assert src.count(a) == 1
src = src.replace(a, '''        if (sameKicks(a, b, off))
        {
            if (g->checkRuns % 200000u == 1u)
                std::fprintf(stderr, "[vu1-par] check sample: good run %llu (program #%d) #%llu after the last barrier; inputs that differ:%s\\n",
                             static_cast<unsigned long long>(s.number), s.program, static_cast<unsigned long long>(s.batchPos), s.inDiff.c_str());
            return;
        }
        ++g->checkBad;''')
(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('sample added')


# Check mode: a run whose packets differ is run again three ways, to see which input it needed.
src = (here / 'vu_core.cpp').read_text(encoding='utf-8')
a = '        std::string inDiff; // check mode: inputs that differed from the one-thread machine\n'
assert src.count(a) == 1
src = src.replace(a, a + '        std::vector<uint8_t> truthIn; // check mode: the one-thread machine\'s memory when queued\n        VU1State truthState{}, startState{};\n')
a = '''                s.inDiff = d;
                s.batchPos = n - g->first;'''
assert src.count(a) == 1
src = src.replace(a, a + '''
                s.truthIn.assign(g->truthMem.begin(), g->truthMem.end());
                s.truthState = g->truth->state();
                s.startState = s.state;''')
a = '''        if (g->checkBad <= 40u)
            std::fprintf(stderr, "[vu1-par] CHECK: run %llu was #%llu after the last barrier; inputs that differ:%s\\n",'''
assert src.count(a) == 1
src = src.replace(a, '''        if (g->checkBad <= 40u && s.truthIn.size() == PS2_VU1_DATA_SIZE)
        {
            // Again with (1) the one-thread machine's qwords 00-3f, (2) its registers, (3) both.
            static VU1Interpreter vu(VU1Interpreter::Unit::VU1);
            std::vector<uint8_t> mem(PS2_VU1_DATA_SIZE);
            const char *names[3] = {"memory", "registers", "both"};
            std::string res;
            for (int k = 0; k < 3; ++k)
            {
                std::memcpy(mem.data(), s.in, PS2_VU1_DATA_SIZE);
                if (k != 1)
                    std::memcpy(mem.data(), s.truthIn.data(), PS2_VU1_DATA_SIZE);
                vu.state() = k == 0 ? s.startState : s.truthState;
                Sink out;
                Sink *const before = t_sink;
                const bool inside = t_inside;
                t_sink = &out;
                t_inside = true;
                vu.execute(s.code, PS2_VU1_CODE_SIZE, mem.data(), PS2_VU1_DATA_SIZE, *s.gs, s.memory, s.pc, s.top, s.itop, s.maxCycles);
                t_sink = before;
                t_inside = inside;
                size_t o = 0;
                res += std::string(" ") + names[k] + (sameKicks(out, b, o) ? ": same" : ": differs");
            }
            std::fprintf(stderr, "[vu1-par] CHECK: run %llu again with the one-thread machine's%s\\n",
                         static_cast<unsigned long long>(s.number), res.c_str());
        }
        if (g->checkBad <= 40u)
            std::fprintf(stderr, "[vu1-par] CHECK: run %llu was #%llu after the last barrier; inputs that differ:%s\\n",''')
(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('variants added')

# Runs finished in order. Some runs of a drawing program carry state to the next run: fixed VU1 qwords they store
# to (base vi0: 020-02a in D873..) and the registers and memory that go with it. In HE_07_U one object is drawn by a
# chain of D873 runs that each go on from the one before; queued in parallel, the later ones started from the state
# before the chain and drew other packets (check mode: 202 runs). Now a run counts as finished only once the run
# before it has, in queue order; a run whose fixed store qwords at the start are not what the run before it left there
# goes on from carried state, and is run again on what one thread would have had: the registers the run before it
# ended with (vf2-vf14 from a setup program in between), its memory, and the VIF writes since. Runs that start
# from the same fixed qwords are not run twice. PS2X_VU1_PAR_ORDER=0 = as before.
src = (here / 'vu_core.cpp').read_text(encoding='utf-8')
a = '        std::atomic<uint32_t> fed{1};\n    };\n'
assert src.count(a) == 1
src = src.replace(a, '''        std::atomic<uint32_t> fed{1};
        // claude-vu16 (order)
        std::atomic<uint64_t> ranNumber{0}; // number + 1 once run
        uint64_t batchFirst = 0;
        bool setupBefore = false, vifAll = false, chain = false;
        std::vector<uint16_t> vifSince; // qwords VIF wrote since the run before was queued
        const std::vector<uint16_t> *fixedStores = nullptr;
    };
''')
a = '        uint64_t runs = 0, barriers = 0, waits = 0, helped = 0, masked = 0, setups = 0, refused = 0;\n'
assert src.count(a) == 1
src = src.replace(a, a + '''        // claude-vu16 (order)
        std::atomic<uint64_t> nextFinal{0};
        std::atomic<uint32_t> finLock{0};
        std::atomic<uint64_t> reruns{0}, chains{0};
        std::atomic<uint64_t> approx{0};
        // finalizer only: one thread's registers after the last finished run, its fixed store qwords (stamped with
        // the batch), and its whole memory when the last run carried state or was run again
        VU1State serialState{};
        uint64_t memNumber = ~0ull;
        uint64_t kStamp[PS2_VU1_DATA_SIZE / 16u]{};
        alignas(64) uint8_t kMem[PS2_VU1_DATA_SIZE];
        alignas(64) uint8_t serialMem[PS2_VU1_DATA_SIZE];
        alignas(64) uint8_t rerunMem[PS2_VU1_DATA_SIZE];
        std::vector<uint16_t> vifSince; // worker
        bool vifAll = false;
''')
a = '''    void runSlot(Slot &s, VU1Interpreter &vu)
    {
        std::memcpy(s.mem, s.in, sizeof(s.mem));'''
assert src.count(a) == 1
src = src.replace(a, '''    int orderMode()
    {
        static const int m = []
        {
            const char *v = std::getenv("PS2X_VU1_PAR_ORDER");
            const int r = v && v[0] >= '0' && v[0] <= '2' ? v[0] - '0' : 1;
            std::fprintf(stderr, "[vu1-par] runs that go on from the run before: %s (PS2X_VU1_PAR_ORDER=0 = as before, 2 = on any fixed qword)\\n",
                         r == 0 ? "not looked at" : r == 1 ? "run again in order" : "run again in order, on any fixed qword");
            return r;
        }();
        return m;
    }
    bool orderOn()
    {
        return orderMode() != 0;
    }
    // Worker only: the fixed VU1 qwords a program stores to (SQ / ISW with base vi0), read from its code once.
    const std::vector<uint16_t> &fixedStoresOf(int32_t program)
    {
        static std::vector<std::vector<uint16_t>> tables;
        static std::vector<uint8_t> ready;
        if (tables.empty())
        {
            tables.resize(vu1aot::g_programCount);
            ready.resize(vu1aot::g_programCount, 0u);
        }
        std::vector<uint16_t> &t = tables[static_cast<size_t>(program)];
        if (ready[static_cast<size_t>(program)])
            return t;
        ready[static_cast<size_t>(program)] = 1u;
        const vu1aot::Program &p = vu1aot::g_programs[program];
        for (uint32_t i = 0; i < p.wordCount; ++i)
        {
            const uint32_t lo = p.words[i].lower;
            const uint32_t op = lo >> 25, r16 = (lo >> 16) & 31u, r11 = (lo >> 11) & 31u;
            const uint16_t q = static_cast<uint16_t>(lo & 0x3FFu);
            if (((op == 1u && r16 == 0u) || (op == 5u && r11 == 0u)) && std::find(t.begin(), t.end(), q) == t.end())
                t.push_back(q);
        }
        std::fprintf(stderr, "[vu1-par] program #%d stores to %zu fixed qwords\\n", program, t.size());
        return t;
    }

    void runCore(Slot &s, VU1Interpreter &vu)
    {
        std::memcpy(s.mem, s.in, sizeof(s.mem));''')
a = '''                s.changes.push_back({static_cast<uint16_t>(block / 16u + 1u), static_cast<uint8_t>(diff >> 4)});
        }
        s.done.store(1u, std::memory_order_release);
        s.done.notify_all();
    }
'''
assert src.count(a) == 1
src = src.replace(a, '''                s.changes.push_back({static_cast<uint16_t>(block / 16u + 1u), static_cast<uint8_t>(diff >> 4)});
        }
        s.chain = false;
        if (s.fixedStores)
            for (uint16_t q : *s.fixedStores)
                if (std::memcmp(s.mem + q * 16u, s.in + q * 16u, 16u) != 0)
                    s.chain = true;
    }

    bool studyOn()
    {
        static const bool on = std::getenv("PS2X_VU1_PAR_STUDY2") != nullptr;
        return on;
    }
    std::mutex g_studyMutex;
    std::map<std::tuple<int, uint64_t, bool>, uint64_t> g_study;
    bool sameKicks(Sink a, Sink b, size_t &off);

    // Finalizer (one thread at a time, in queue order): run f again when the fixed qwords it starts from are not what
    // the run before it left there, i.e. it goes on from state that run carried.
    void finalize(Slot &f, VU1Interpreter &vu)
    {
        bool need = false;
        uint64_t cells = 0; // study: which fixed qwords differed (bit q - 0x20)
        if (f.batchFirst < f.number && f.fixedStores)
            for (uint16_t q : *f.fixedStores)
                if (g->kStamp[q] == f.batchFirst + 1u && std::memcmp(f.in + q * 16u, g->kMem + q * 16u, 16u) != 0)
                {
                    need = true;
                    if (q >= 0x20u && q < 0x60u)
                        cells |= 1ull << (q - 0x20u);
                }
        // A run goes on from the one before only when both its count qword (020) and its saved loop qword (024)
        // differ: the only reruns that changed packets (202 of about 900,000 in four areas, all D873.. in HE_07_U).
        // PS2X_VU1_PAR_ORDER=2: any fixed qword, as cautious as it gets.
        if (need && orderMode() == 1)
            need = (cells & 0x11u) == 0x11u;
        Sink before;
        if (need && studyOn())
            before = f.kicks;
        if (need)
        {
            VU1State st = g->serialState;
            if (f.setupBefore)
                for (uint32_t r = 2; r <= 14u; ++r)
                    std::memcpy(st.vf[r], f.startState.vf[r], 16u);
            if (g->memNumber == f.number - 1u && !f.vifAll)
            {
                std::memcpy(g->rerunMem, g->serialMem, PS2_VU1_DATA_SIZE);
                for (uint16_t q : f.vifSince)
                    std::memcpy(g->rerunMem + q * 16u, f.in + q * 16u, 16u);
            }
            else
            {
                // no whole memory kept for the run before: its fixed qwords only
                std::memcpy(g->rerunMem, f.in, PS2_VU1_DATA_SIZE);
                for (uint16_t q : *f.fixedStores)
                    if (g->kStamp[q] == f.batchFirst + 1u)
                        std::memcpy(g->rerunMem + q * 16u, g->kMem + q * 16u, 16u);
                g->approx.fetch_add(1u, std::memory_order_relaxed);
            }
            std::memcpy(f.in, g->rerunMem, PS2_VU1_DATA_SIZE);
            f.state = st;
            runCore(f, vu);
            g->reruns.fetch_add(1u, std::memory_order_relaxed);
            if (studyOn())
            {
                size_t o = 0;
                const bool changed = !sameKicks(before, f.kicks, o);
                std::lock_guard<std::mutex> lock(g_studyMutex);
                ++g_study[{static_cast<int>(f.program), cells, changed}];
            }
        }
        if (f.chain)
            g->chains.fetch_add(1u, std::memory_order_relaxed);
        g->serialState = f.state;
        if (f.fixedStores)
            for (uint16_t q : *f.fixedStores)
            {
                std::memcpy(g->kMem + q * 16u, f.mem + q * 16u, 16u);
                g->kStamp[q] = f.batchFirst + 1u;
            }
        if (f.chain || need)
        {
            std::memcpy(g->serialMem, f.mem, PS2_VU1_DATA_SIZE);
            g->memNumber = f.number;
        }
        f.done.store(1u, std::memory_order_release);
        f.done.notify_all();
    }

    void finishInOrder(VU1Interpreter &vu)
    {
        for (;;)
        {
            uint32_t free = 0u;
            if (!g->finLock.compare_exchange_strong(free, 1u))
                return; // the thread that has it looks again after letting go
            for (;;)
            {
                const uint64_t k = g->nextFinal.load();
                Slot &f = g->slots[k % kSlots];
                if (f.ranNumber.load() != k + 1u)
                    break;
                finalize(f, vu);
                g->nextFinal.store(k + 1u);
            }
            g->finLock.store(0u);
            const uint64_t k = g->nextFinal.load();
            if (g->slots[k % kSlots].ranNumber.load() != k + 1u)
                return;
        }
    }

    void runSlot(Slot &s, VU1Interpreter &vu)
    {
        runCore(s, vu);
        if (!orderOn())
        {
            s.done.store(1u, std::memory_order_release);
            s.done.notify_all();
            return;
        }
        s.ranNumber.store(s.number + 1u);
        finishInOrder(vu);
    }
''')
a = '''        g->setupRan = false;
        g_ps2xVu1parPending = 1;'''
assert src.count(a) == 1
src = src.replace(a, '''        s.batchFirst = g->first;
        s.setupBefore = g->setupRan;
        s.startState = s.state;
        s.fixedStores = orderOn() ? &fixedStoresOf(program) : nullptr;
        s.vifSince.swap(g->vifSince);
        g->vifSince.clear();
        s.vifAll = g->vifAll;
        g->vifAll = false;
        g->setupRan = false;
        g_ps2xVu1parPending = 1;''')
a = '''        g->vifMark[q] = mark;
        if (check)'''
assert src.count(a) == 1
src = src.replace(a, '''        g->vifMark[q] = mark;
        if (g->vifSince.size() < 4096u)
            g->vifSince.push_back(static_cast<uint16_t>(q));
        else
            g->vifAll = true;
        if (check)''')
a = '''        g->runs = g->barriers = g->setups = g->waits = g->helped = g->masked = g->refused = 0u;
'''
assert src.count(a) == 1
src = src.replace(a, '''        if (orderOn())
            std::fprintf(stderr, "[vu1-par] %.1fs: %llu runs carried state, %llu runs run again after one (%llu without the whole memory before)\\n", secs,
                         static_cast<unsigned long long>(g->chains.exchange(0u)), static_cast<unsigned long long>(g->reruns.exchange(0u)),
                         static_cast<unsigned long long>(g->approx.exchange(0u)));
        if (studyOn())
        {
            std::lock_guard<std::mutex> lock(g_studyMutex);
            for (const auto &[k, v] : g_study)
                std::fprintf(stderr, "[vu1-par] study: program #%d cells %llx packets %s: %llu\\n", std::get<0>(k),
                             static_cast<unsigned long long>(std::get<1>(k)), std::get<2>(k) ? "CHANGED" : "same",
                             static_cast<unsigned long long>(v));
            g_study.clear();
        }
''' + a)
(here / 'vu_core.cpp').write_text(src, encoding='utf-8')
print('order added')
