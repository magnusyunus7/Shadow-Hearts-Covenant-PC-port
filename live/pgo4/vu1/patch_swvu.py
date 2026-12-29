"""patch_swvu.py [out]: claude-vu16/vu_core.cpp with less work around the VU1 programs on the helper threads (same results).
PS2X_VU1_LEAN = sum of: 1 changed qwords listed, committed and VIF writes marked faster; 2 at most one helper looks for work, the others sleep;
4 the GS front thread runs queued slots while it waits for one. Default DEF, 0 = as before."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; s=(h.parent/'claude-vu16'/'vu_core.cpp').read_text(encoding='utf-8'); DEF=3
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""    constexpr uint32_t kSlots = 16u;
""","""    // claude-swvu: see patch_swvu.py.
    int leanRead()
    {
        const char *v = std::getenv("PS2X_VU1_LEAN");
        const int m = v && *v ? std::atoi(v) : %d;
        std::fprintf(stderr, "[vu1-par] lean: %%d (PS2X_VU1_LEAN, 0 = as before; 1 lists, 2 one waiting helper, 4 front thread helps)\\n", m);
        return m;
    }
    const int g_lean = leanRead();

    constexpr uint32_t kSlots = 16u;
"""%DEF)
sub("""        std::vector<Change> changes;
""","""        std::vector<Change> changes;
        uint32_t listCount = 0;                      // claude-swvu: qword | lanes << 16
        uint32_t list[PS2_VU1_DATA_SIZE / 16u + 4u]; // instead of changes
""")
sub("""        std::unique_ptr<VU1Interpreter> own; // the worker's, for slots it runs while waiting
""","""        std::unique_ptr<VU1Interpreter> own; // the worker's, for slots it runs while waiting
        // claude-swvu
        alignas(64) std::atomic<uint32_t> looking{0}; // a helper is looking for work
        std::atomic<uint32_t> asleep{0};
""")
sub("""        s.changes.clear();
        for (uint32_t block = 0; block < PS2_VU1_DATA_SIZE; block += 32u)
        {
""","""        s.changes.clear();
        if (g_lean & 1)
        {
            uint32_t n = 0;
            for (uint32_t block = 0; block < PS2_VU1_DATA_SIZE; block += 64u)
            {
                const __m256i a = _mm256_cmpeq_epi32(_mm256_load_si256(reinterpret_cast<const __m256i *>(s.in + block)),
                                                     _mm256_load_si256(reinterpret_cast<const __m256i *>(s.mem + block)));
                const __m256i b = _mm256_cmpeq_epi32(_mm256_load_si256(reinterpret_cast<const __m256i *>(s.in + block + 32u)),
                                                     _mm256_load_si256(reinterpret_cast<const __m256i *>(s.mem + block + 32u)));
                const uint32_t diff = (static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(a))) |
                                       static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(b))) << 8) ^ 0xFFFFu;
                if (diff == 0u)
                    continue;
                for (uint32_t i = 0; i < 4u; ++i)
                {
                    const uint32_t lanes = (diff >> (4u * i)) & 0x0Fu;
                    s.list[n] = (block / 16u + i) | lanes << 16;
                    n += lanes != 0u;
                }
            }
            s.listCount = n;
        }
        else
        for (uint32_t block = 0; block < PS2_VU1_DATA_SIZE; block += 32u)
        {
""")
sub("""            for (const Change &c : s.changes)
            {
""","""            if (g_lean & 1)
            {
                static const __m128i bit = _mm_setr_epi32(1, 2, 4, 8);
                for (uint32_t i = 0; i < s.listCount; ++i)
                {
                    const uint32_t c = s.list[i], q = c & 0xFFFFu;
                    if (g->vifMark[q] > s.number)
                        continue; // VIF has written here since
                    __m128i *to = reinterpret_cast<__m128i *>(g->data + q * 16u);
                    const __m128i mask = _mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(static_cast<int>(c >> 16)), bit), bit);
                    _mm_storeu_si128(to, _mm_blendv_epi8(_mm_loadu_si128(to), _mm_load_si128(reinterpret_cast<const __m128i *>(s.mem + q * 16u)), mask));
                }
            }
            else
            for (const Change &c : s.changes)
            {
""")
sub("""        for (;;)
        {
            Slot *s = take();
            for (uint32_t i = 0; !s && i < 1500u; ++i)
""","""        while (g_lean & 2)
        {
            Slot *s = take();
            if (!s && g->looking.exchange(1u) == 0u)
            {
                for (uint32_t i = 0; !s && i < 1500u; ++i)
                {
                    _mm_pause();
                    s = take();
                }
                g->looking.store(0u);
                if (!s)
                    s = take(); // queued while it still counted as looking
            }
            if (!s)
            {
                const uint64_t h = g->head.load();
                if (g->tail.load() < h)
                    continue;
                g->asleep.fetch_add(1u);
                g->head.wait(h);
                g->asleep.fetch_sub(1u);
                continue;
            }
            if (g->asleep.load() != 0u && g->looking.load() == 0u && g->tail.load() < g->head.load())
                g->head.notify_one(); // more than this one can do
            runSlot(*s, *vu);
        }
        for (;;)
        {
            Slot *s = take();
            for (uint32_t i = 0; !s && i < 1500u; ++i)
""")
sub("""        g->head.store(n + 1u, std::memory_order_release);
        g->head.notify_one();
""","""        if (g_lean & 2)
        {
            g->head.store(n + 1u);
            if (g->looking.load() == 0u && g->asleep.load() != 0u)
                g->head.notify_one();
        }
        else
        {
            g->head.store(n + 1u, std::memory_order_release);
            g->head.notify_one();
        }
""")
sub("""    const bool check = vu1mt::mode() == 2;
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint32_t q""","""    const bool check = vu1mt::mode() == 2;
    if ((vu1mt::g_lean & 1) && !check && g->vifSince.size() + count <= 4096u)
    {
        const size_t old = g->vifSince.size();
        g->vifSince.resize(old + count);
        uint16_t *since = g->vifSince.data() + old;
        const uint32_t run = cl >= wl ? std::max(1u, wl) : count, step = cl;
        for (uint32_t i = 0, base = addr; i < count; base += step)
            for (uint32_t k = 0; k < run && i < count; ++k, ++i)
            {
                const uint32_t q = (base + k) & 0x3FFu;
                g->vifMark[q] = mark;
                since[i] = static_cast<uint16_t>(q);
            }
        return;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint32_t q""")
sub("""    for (uint32_t i = 0; i < 3000u && !s.done.load(std::memory_order_acquire); ++i)
        _mm_pause();
""","""    if (vu1mt::g_lean & 4)
    {
        static thread_local std::unique_ptr<VU1Interpreter> own;
        while (!s.done.load(std::memory_order_acquire))
        {
            vu1mt::Slot *other = vu1mt::take();
            if (!other)
                break;
            if (!own)
                own = std::make_unique<VU1Interpreter>(VU1Interpreter::Unit::VU1);
            vu1mt::runSlot(*other, *own);
        }
    }
    for (uint32_t i = 0; i < 3000u && !s.done.load(std::memory_order_acquire); ++i)
        _mm_pause();
""")
(h/(sys.argv[1] if len(sys.argv)>1 else 'core_new.cpp')).write_text(s,encoding='utf-8')
