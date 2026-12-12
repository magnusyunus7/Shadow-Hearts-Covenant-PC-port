// claude-vu1mt: VU1 programs on several threads (PS2X_VU1_PAR=0 = off, 2 = on with check).
//
// Two drawing programs take most of the VU1 time in the field. What they send to the GS depends
// only on registers that the small setup programs load, which they do not change, and on their own
// input in VU1 memory. So the MTVU worker does not run them: it copies the registers and the 16 KB
// of VU1 memory into a slot, queues "the packets of slot n" for the GS front thread at that place
// in its stream, and goes on with the next VIF command; helper threads run the slots. Their memory
// writes are put into the real VU1 memory later, in order, except where VIF has written since.
// Every other program is a barrier: all slots are finished and committed first, then it runs here
// as before. Commits happen only at barriers and when a slot is used again, so what a program sees
// never depends on timing.
namespace vu1mt
{
    struct Sink
    {
        std::vector<uint8_t> bytes;
        std::vector<uint32_t> sizes;
        void clear()
        {
            bytes.clear();
            sizes.clear();
        }
    };
    thread_local Sink *t_sink = nullptr;   // XGKICK packets go here when set
    thread_local Sink *t_tee = nullptr;    // check mode: packets of other programs, also copied here
    thread_local bool t_inside = false;    // a slot (or check) run on this thread
    thread_local double t_seconds = 0.0;   // run()'s time of the last such run

    struct Change
    {
        uint16_t qword;
        uint8_t lanes;
    };

    constexpr uint32_t kSlots = 16u;
    struct Slot
    {
        alignas(64) uint8_t in[PS2_VU1_DATA_SIZE];
        alignas(64) uint8_t mem[PS2_VU1_DATA_SIZE];
        VU1State state{};
        uint8_t *code = nullptr;
        GS *gs = nullptr;
        PS2Memory *memory = nullptr;
        uint32_t pc = 0, top = 0, itop = 0, maxCycles = 0;
        uint64_t number = 0;
        int32_t program = -1;
        bool loads = false;
        float regsIn[4][4]{}; // vf7-vf10
        double seconds = 0.0;
        Sink kicks;
        Sink expected; // check mode
        std::vector<Change> changes;
        std::atomic<uint32_t> done{1};
        std::atomic<uint32_t> fed{1};
    };

    struct State
    {
        Slot slots[kSlots];
        std::atomic<uint64_t> head{0}; // slots queued so far
        std::atomic<uint64_t> tail{0}; // slots taken so far
        uint64_t committed = 0;        // worker only
        uint64_t vifMark[PS2_VU1_DATA_SIZE / 16u]{};
        VU1Interpreter *main = nullptr;
        uint8_t *data = nullptr;
        bool setupRan = false; // a setup program ran since the last dispatch
        // The first drawing program also loads vf7-vf10, which the second leaves alone: for drain().
        float loaded[4][4]{};
        uint64_t loadedBy = 0, first = 0, setupAt = 0;
        std::unique_ptr<VU1Interpreter> own; // the worker's, for slots it runs while waiting
        // check mode
        std::unique_ptr<VU1Interpreter> truth;
        std::vector<uint8_t> truthMem;
        std::vector<uint16_t> touched;
        bool truthOn = false;
        Sink tee, teeExpected;
        uint64_t otherRuns = 0, otherKicks = 0, otherBad = 0;
        uint64_t checkRuns = 0, checkBad = 0, checkBarriers = 0, checkBadMem = 0, checkBadState = 0;
        std::map<std::string, uint32_t> badWhere;
        // statistics
        uint64_t runs = 0, barriers = 0, waits = 0, helped = 0, masked = 0, setups = 0, refused = 0;
        std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    };
    State *g = nullptr; // never freed

    int modeRead()
    {
        const char *v = std::getenv("PS2X_VU1_PAR");
        const int mode = v && v[0] >= '0' && v[0] <= '2' ? v[0] - '0' : 1;
        std::fprintf(stderr, "[vu1-par] drawing programs on helper threads: %s (PS2X_VU1_PAR=%d)\n",
                     mode == 0 ? "off" : mode == 2 ? "on, with check" : "on", mode);
        return mode;
    }
    int mode()
    {
        static const int m = modeRead();
        return m;
    }

    enum class Kind
    {
        Serial,
        Setup,
        Draw
    };
    Kind kindOf(uint64_t key)
    {
        switch (key)
        {
        case 0xD873C9C44AFD0E17ull:
        case 0xB30A39638CDAA8D9ull:
            return Kind::Draw;
        case 0x52EFDABE5F47D1AEull: // entries 0168 and 0170: load vf2-vf14 from low VU1 memory, nothing else
        case 0xC85797AE80130B95ull:
            return Kind::Setup;
        default:
            return Kind::Serial;
        }
    }

    void runSlot(Slot &s, VU1Interpreter &vu)
    {
        std::memcpy(s.mem, s.in, sizeof(s.mem));
        vu.state() = s.state;
        s.kicks.clear();
        Sink *const before = t_sink;
        const bool inside = t_inside;
        t_sink = &s.kicks;
        t_inside = true;
        t_seconds = 0.0;
        vu.execute(s.code, PS2_VU1_CODE_SIZE, s.mem, PS2_VU1_DATA_SIZE, *s.gs, s.memory, s.pc, s.top, s.itop, s.maxCycles);
        t_sink = before;
        t_inside = inside;
        s.state = vu.state();
        s.seconds = t_seconds;
        s.changes.clear();
        for (uint32_t block = 0; block < PS2_VU1_DATA_SIZE; block += 32u)
        {
            const __m256i eq = _mm256_cmpeq_epi32(_mm256_load_si256(reinterpret_cast<const __m256i *>(s.in + block)),
                                                  _mm256_load_si256(reinterpret_cast<const __m256i *>(s.mem + block)));
            const uint32_t diff = static_cast<uint32_t>(~_mm256_movemask_ps(_mm256_castsi256_ps(eq))) & 0xFFu;
            if (diff & 0x0Fu)
                s.changes.push_back({static_cast<uint16_t>(block / 16u), static_cast<uint8_t>(diff & 0x0Fu)});
            if (diff & 0xF0u)
                s.changes.push_back({static_cast<uint16_t>(block / 16u + 1u), static_cast<uint8_t>(diff >> 4)});
        }
        s.done.store(1u, std::memory_order_release);
        s.done.notify_all();
    }

    Slot *take()
    {
        uint64_t t = g->tail.load(std::memory_order_acquire);
        while (t < g->head.load(std::memory_order_acquire))
            if (g->tail.compare_exchange_weak(t, t + 1u, std::memory_order_acq_rel))
                return &g->slots[t % kSlots];
        return nullptr;
    }

    void helperLoop(uint32_t index)
    {
        char name[16];
        std::snprintf(name, sizeof(name), "vu1par%u", index);
        ps2x_mtvuHelperThread(name);
        auto vu = std::make_unique<VU1Interpreter>(VU1Interpreter::Unit::VU1);
        for (;;)
        {
            Slot *s = take();
            for (uint32_t i = 0; !s && i < 1500u; ++i)
            {
                _mm_pause();
                s = take();
            }
            if (!s)
            {
                const uint64_t h = g->head.load(std::memory_order_acquire);
                if (g->tail.load(std::memory_order_acquire) >= h)
                    g->head.wait(h, std::memory_order_acquire);
                continue;
            }
            runSlot(*s, *vu);
        }
    }

    void start()
    {
        g = new State();
        g->own = std::make_unique<VU1Interpreter>(VU1Interpreter::Unit::VU1);
        uint32_t count = 3u;
        if (const char *v = std::getenv("PS2X_VU1_PAR_THREADS"); v && v[0] >= '1' && v[0] <= '6')
            count = static_cast<uint32_t>(v[0] - '0');
        for (uint32_t i = 0; i < count; ++i)
            std::thread(helperLoop, i).detach();
        std::fprintf(stderr, "[vu1-par] %u helper threads\n", count);
    }

    // Worker only: waits for a slot, running queued slots itself meanwhile.
    void waitDone(Slot &s)
    {
        if (s.done.load(std::memory_order_acquire))
            return;
        ++g->waits;
        uint32_t spins = 0;
        while (!s.done.load(std::memory_order_acquire))
        {
            if (Slot *other = take())
            {
                ++g->helped;
                runSlot(*other, *g->own);
                continue;
            }
            if (++spins < 4000u)
                _mm_pause();
            else
                std::this_thread::yield();
        }
    }

    // GIF packet with the parts the GS never looks at cleared (register list beyond NREG).
    void normalizeGif(std::vector<uint8_t> &p, size_t begin, size_t end)
    {
        size_t at = begin;
        while (at + 16u <= end)
        {
            uint64_t lo, hi;
            std::memcpy(&lo, p.data() + at, 8);
            std::memcpy(&hi, p.data() + at + 8, 8);
            const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
            const uint32_t flg = static_cast<uint32_t>(lo >> 58) & 3u;
            uint32_t nreg = static_cast<uint32_t>(lo >> 60) & 15u;
            if (nreg == 0u)
                nreg = 16u;
            if (flg >= 2u)
                hi = 0u;
            else if (nreg < 16u)
                hi &= (1ull << (nreg * 4u)) - 1u;
            lo &= ~0x00003FFFFFFF0000ull;
            std::memcpy(p.data() + at, &lo, 8);
            std::memcpy(p.data() + at + 8, &hi, 8);
            at += 16u;
            if (flg == 0u) // PACKED: the bits of each register that the GS does not use
                for (uint32_t i = 0; i < nloop * nreg && at + 16ull * i + 16u <= end; ++i)
                {
                    static const uint64_t mask[16][2] = {
                        {0x7FFull, 0}, {0x000000FF000000FFull, 0x000000FF000000FFull}, {~0ull, 0xFFFFFFFFull},
                        {0x00003FFF00003FFFull, 0}, {0x0000FFFF0000FFFFull, 0x00008FF00FFFFFF0ull},
                        {0x0000FFFF0000FFFFull, 0x00008000FFFFFFFFull}, {~0ull, 0}, {~0ull, 0}, {~0ull, 0}, {~0ull, 0},
                        {0, 0x00000FF000000000ull}, {~0ull, ~0ull}, {0x0000FFFF0000FFFFull, 0x00008FF00FFFFFF0ull},
                        {0x0000FFFF0000FFFFull, 0x00008000FFFFFFFFull}, {~0ull, 0xFFull}, {0, 0}};
                    const uint64_t *m = mask[(hi >> (4u * (i % nreg))) & 15u];
                    uint64_t v[2];
                    std::memcpy(v, p.data() + at + 16ull * i, 16);
                    v[0] &= m[0];
                    v[1] &= m[1];
                    std::memcpy(p.data() + at + 16ull * i, v, 16);
                }
            at += 16ull * (flg == 0u ? nloop * nreg : flg == 1u ? (nloop * nreg + 1u) / 2u : nloop);
        }
    }

    void bad(const std::string &where)
    {
        ++g->badWhere[where];
    }

    bool sameKicks(Sink a, Sink b, size_t &off)
    {
        for (Sink *x : {&a, &b})
        {
            size_t at = 0;
            for (uint32_t n : x->sizes)
            {
                normalizeGif(x->bytes, at, at + n);
                at += n;
            }
        }
        off = 0;
        if (a.sizes == b.sizes && a.bytes == b.bytes)
            return true;
        while (off < a.bytes.size() && off < b.bytes.size() && a.bytes[off] == b.bytes[off])
            ++off;
        return false;
    }

    void checkKicks(Slot &s)
    {
        ++g->checkRuns;
        const Sink &a = s.kicks, &b = s.expected;
        size_t off = 0;
        if (sameKicks(a, b, off))
            return;
        ++g->checkBad;
        char t[96];
        std::snprintf(t, sizeof(t), "gif #%d %s", s.program, a.sizes != b.sizes ? "sizes" : "bytes");
        bad(t);
        if (g->checkBad <= 12u)
            std::fprintf(stderr, "[vu1-par] CHECK: packets of run %llu (program #%d, top %03x) differ: %zu/%zu kicks, %zu/%zu bytes, first at %zu\n",
                         static_cast<unsigned long long>(s.number), s.program, s.top, a.sizes.size(), b.sizes.size(),
                         a.bytes.size(), b.bytes.size(), off);
    }

    void noteTime(AotStats &stats, int32_t program, double seconds)
    {
        ++stats.aotRuns;
        stats.busySeconds += seconds;
        stats.aotSeconds += seconds;
        if (!g_progStats || program < 0)
            return;
        if (stats.progSeconds.empty())
        {
            stats.progSeconds.resize(vu1aot::g_programCount, 0.0);
            stats.progRuns.resize(vu1aot::g_programCount, 0u);
        }
        if (static_cast<size_t>(program) < stats.progSeconds.size())
        {
            stats.progSeconds[static_cast<size_t>(program)] += seconds;
            ++stats.progRuns[static_cast<size_t>(program)];
        }
    }

    // Worker only: slot memory writes into VU1 memory, in order, up to (not including) `upto`.
    void commitTo(uint64_t upto)
    {
        while (g->committed < upto)
        {
            Slot &s = g->slots[g->committed % kSlots];
            waitDone(s);
            for (const Change &c : s.changes)
            {
                if (g->vifMark[c.qword] > s.number)
                    continue; // VIF has written here since
                uint32_t *to = reinterpret_cast<uint32_t *>(g->data + c.qword * 16u);
                const uint32_t *from = reinterpret_cast<const uint32_t *>(s.mem + c.qword * 16u);
                for (uint32_t i = 0; i < 4u; ++i)
                    if (c.lanes & (1u << i))
                        to[i] = from[i];
            }
            if (s.loads && std::memcmp(s.state.vf[7], s.regsIn, sizeof(s.regsIn)) != 0) // not always
            {
                g->loadedBy = s.number + 1u;
                for (uint32_t r = 0; r < 4u; ++r)
                    std::memcpy(g->loaded[r], s.state.vf[7u + r], 16u);
            }
            if (mode() == 2)
                checkKicks(s);
            noteTime(t_aotStats, s.program, s.seconds);
            g_ps2xStatXgkicks += static_cast<uint32_t>(s.kicks.sizes.size());
            ++g->committed;
        }
    }

    void copyTouched()
    {
        for (uint16_t q : g->touched)
            std::memcpy(g->truthMem.data() + q * 16u, g->data + q * 16u, 16u);
        g->touched.clear();
    }

    void report()
    {
        const auto now = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(now - g->last).count();
        if (secs < 10.0)
            return;
        g->last = now;
        std::fprintf(stderr, "[vu1-par] %.1fs: %llu runs on helpers, %llu barriers, %llu setup programs past them, waited %llu times (ran %llu here), %llu masked uploads, %llu not possible\n",
                     secs, static_cast<unsigned long long>(g->runs), static_cast<unsigned long long>(g->barriers),
                     static_cast<unsigned long long>(g->setups), static_cast<unsigned long long>(g->waits),
                     static_cast<unsigned long long>(g->helped), static_cast<unsigned long long>(g->masked),
                     static_cast<unsigned long long>(g->refused));
        g->runs = g->barriers = g->setups = g->waits = g->helped = g->masked = g->refused = 0u;
        if (mode() == 2)
        {
            std::fprintf(stderr, "[vu1-par] check so far: %llu runs, %llu with other packets; %llu barriers, %llu with other memory, %llu with other registers",
                         static_cast<unsigned long long>(g->checkRuns), static_cast<unsigned long long>(g->checkBad),
                         static_cast<unsigned long long>(g->checkBarriers), static_cast<unsigned long long>(g->checkBadMem),
                         static_cast<unsigned long long>(g->checkBadState));
            std::fprintf(stderr, "; other programs: %llu runs, %llu packets, %llu runs with other packets",
                         static_cast<unsigned long long>(g->otherRuns), static_cast<unsigned long long>(g->otherKicks),
                         static_cast<unsigned long long>(g->otherBad));
            uint32_t n = 0;
            for (const auto &[where, count] : g->badWhere)
                if (++n <= 40u)
                    std::fprintf(stderr, "; %s=%u", where.c_str(), count);
            std::fprintf(stderr, "\n");
        }
    }

    void checkBarrier()
    {
        copyTouched();
        ++g->checkBarriers;
        VU1State &a = g->main->state();
        const VU1State &b = g->truth->state();
        bool regs = false;
        const auto note = [&](const char *what, int n)
        {
            regs = true;
            char t[24];
            std::snprintf(t, sizeof(t), n < 0 ? "%s" : "%s%d", what, n);
            bad(t);
        };
        for (int r = 0; r < 32; ++r)
            if (std::memcmp(a.vf[r], b.vf[r], 16) != 0)
                note("vf", r);
        for (int r = 0; r < 16; ++r)
            if (a.vi[r] != b.vi[r])
                note("vi", r);
        if (std::memcmp(a.acc, b.acc, 16) != 0) note("acc", -1);
        if (std::memcmp(&a.q, &b.q, 4) != 0) note("q", -1);
        if (std::memcmp(&a.p, &b.p, 4) != 0) note("p", -1);
        if (std::memcmp(&a.i, &b.i, 4) != 0) note("i", -1);
        if (a.r != b.r) note("r", -1);
        if (a.mac != b.mac) note("mac", -1);
        if (a.clip != b.clip) note("clip", -1);
        if (a.status != b.status) note("status", -1);
        g->checkBadState += regs;
        if (std::memcmp(g->data, g->truthMem.data(), PS2_VU1_DATA_SIZE) != 0)
        {
            ++g->checkBadMem;
            uint32_t q = 0;
            while (std::memcmp(g->data + q * 16u, g->truthMem.data() + q * 16u, 16u) == 0)
                ++q;
            char t[24];
            std::snprintf(t, sizeof(t), "mem %03x", q & ~0x0Fu);
            bad(t);
            // Not made the same again: what the other programs draw with it is compared too (SerialCheck).
        }
    }

    // Check mode: every program that is not queued runs twice as well, the first time on the
    // registers and memory of a machine that never queued anything; the packets must be the same.
    struct SerialCheck
    {
        bool on = false;
        uint32_t pc = 0;
        void begin()
        {
            on = true;
            copyTouched();
            g->tee.clear();
            g->teeExpected.clear();
            t_sink = &g->teeExpected;
            t_inside = true;
        }
        void main()
        {
            t_inside = false;
            t_sink = nullptr;
            t_tee = &g->tee;
        }
        ~SerialCheck()
        {
            if (!on)
                return;
            t_tee = nullptr;
            ++g->otherRuns;
            g->otherKicks += g->tee.sizes.size();
            size_t off = 0;
            if (sameKicks(g->tee, g->teeExpected, off))
                return;
            ++g->otherBad;
            char t[64];
            std::snprintf(t, sizeof(t), "other program %03x", pc);
            bad(t);
            if (g->otherBad <= 12u)
                std::fprintf(stderr, "[vu1-par] CHECK: packets of the program at %03x differ: %zu/%zu kicks, %zu/%zu bytes, first at %zu\n",
                             pc, g->tee.sizes.size(), g->teeExpected.sizes.size(), g->tee.bytes.size(), g->teeExpected.bytes.size(), off);
            if (g->otherBad <= 3u)
                for (size_t q = 0; q + 16u <= g->tee.bytes.size() && q + 16u <= g->teeExpected.bytes.size() && q < 1024u; q += 16u)
                {
                    uint32_t a[4], b[4];
                    std::memcpy(a, g->tee.bytes.data() + q, 16);
                    std::memcpy(b, g->teeExpected.bytes.data() + q, 16);
                    std::fprintf(stderr, "[vu1-par]   %03zx: %08x %08x %08x %08x | %08x %08x %08x %08x\n", q, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
                }
        }
    };

    // Worker only: everything in flight finished and visible.
    void drain()
    {
        if (!g || g_ps2xVu1parPending == 0)
            return;
        ++g->barriers;
        const uint64_t head = g->head.load(std::memory_order_relaxed);
        const Slot &lastSlot = g->slots[(head - 1u) % kSlots];
        commitTo(head);
        VU1State &st = g->main->state();
        const VU1State now = st;
        st = lastSlot.state;
        st.cycles = now.cycles;
        if (g->setupRan) // the setup programs that ran after it: vf2-vf14
            for (uint32_t r = 2; r <= 14u; ++r)
                std::memcpy(st.vf[r], now.vf[r], sizeof(st.vf[r]));
        else if (g->loadedBy > std::max(g->first, g->setupAt))
            for (uint32_t r = 0; r < 4u; ++r)
                std::memcpy(st.vf[7u + r], g->loaded[r], 16u);
        g->setupRan = false;
        g_ps2xVu1parPending = 0;
        if (mode() == 2)
            checkBarrier();
        report();
    }

    // Worker only. True: the run has been queued.
    bool dispatch(VU1Interpreter *vu, uint8_t *code, uint8_t *data, GS &gs, PS2Memory *memory, uint32_t pc,
                  uint32_t top, uint32_t itop, uint32_t maxCycles, int32_t program)
    {
        if (!g)
            start();
        const uint64_t n = g->head.load(std::memory_order_relaxed);
        Slot &s = g->slots[n % kSlots];
        if (n >= kSlots && g->committed <= n - kSlots)
            commitTo(n - kSlots + 1u);
        if (!s.fed.load(std::memory_order_acquire))
        {
            ps2x_gsfrontPublish();
            uint32_t spins = 0;
            while (!s.fed.load(std::memory_order_acquire))
            {
                if (Slot *other = take())
                {
                    ++g->helped;
                    runSlot(*other, *g->own);
                }
                else if (++spins < 2000u)
                    _mm_pause();
                else
                    s.fed.wait(0u, std::memory_order_acquire);
            }
        }
        const bool first = g_ps2xVu1parPending == 0;
        g->main = vu;
        g->data = data;
        if (first)
            g->committed = g->first = n;
        std::memcpy(s.in, data, sizeof(s.in));
        s.state = vu->state();
        std::memcpy(s.regsIn, s.state.vf[7], sizeof(s.regsIn));
        s.code = code;
        s.gs = &gs;
        s.memory = memory;
        s.pc = pc;
        s.top = top;
        s.itop = itop;
        s.maxCycles = maxCycles;
        s.number = n;
        s.program = program;
        s.loads = vu1aot::g_programs[program].key == 0xD873C9C44AFD0E17ull;
        s.done.store(0u, std::memory_order_relaxed);
        s.fed.store(0u, std::memory_order_relaxed);
        if (mode() == 2)
        {
            if (!g->truth)
                g->truth = std::make_unique<VU1Interpreter>(VU1Interpreter::Unit::VU1);
            if (!g->truthOn)
            {
                g->truthOn = true;
                g_ps2xVu1parMark = 1;
                g->truthMem.assign(data, data + PS2_VU1_DATA_SIZE);
                g->touched.clear();
                g->truth->state() = vu->state();
            }
            copyTouched();
            s.expected.clear();
            t_sink = &s.expected;
            t_inside = true;
            g->truth->execute(code, PS2_VU1_CODE_SIZE, g->truthMem.data(), PS2_VU1_DATA_SIZE, gs, memory, pc, top, itop, maxCycles);
            t_inside = false;
            t_sink = nullptr;
        }
        g->setupRan = false;
        g_ps2xVu1parPending = 1;
        ++g->runs;
        ps2x_gsfrontAppendSlot(&s);
        g->head.store(n + 1u, std::memory_order_release);
        g->head.notify_one();
        if ((n & 7u) == 7u)
            ps2x_gsfrontPublish();
        return true;
    }

    // A setup program has run here while slots were in flight.
    void setupRan(uint8_t *code, GS &gs, PS2Memory *memory, uint32_t pc, uint32_t top, uint32_t itop, uint32_t maxCycles)
    {
        ++g->setups;
        g->setupRan = true;
        g->setupAt = g->head.load(std::memory_order_relaxed);
        if (mode() == 2)
        {
            copyTouched();
            Sink none;
            t_sink = &none;
            t_inside = true;
            g->truth->execute(code, PS2_VU1_CODE_SIZE, g->truthMem.data(), PS2_VU1_DATA_SIZE, gs, memory, pc, top, itop, maxCycles);
            t_inside = false;
            t_sink = nullptr;
        }
    }
}
