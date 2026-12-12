// claude-vu1mt: called by the VIF1 interpreter and the MTVU worker (see vu1mt above).
void ps2x_vu1parDrain()
{
    vu1mt::drain();
}

// VIF UNPACK wrote `count` vectors from `addr` (STCYCL cl/wl).
void ps2x_vu1parMarkVif(uint32_t addr, uint32_t count, uint32_t cl, uint32_t wl)
{
    vu1mt::State *g = vu1mt::g;
    if (!g)
        return;
    const uint64_t mark = g->head.load(std::memory_order_relaxed);
    const bool check = vu1mt::mode() == 2;
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint32_t q = (cl >= wl ? addr + (i / wl) * cl + i % wl : addr + i) & 0x3FFu;
        g->vifMark[q] = mark;
        if (check)
            g->touched.push_back(static_cast<uint16_t>(q));
    }
}

void ps2x_vu1parNoteMasked()
{
    if (vu1mt::g)
        ++vu1mt::g->masked;
}

// GS front thread: the packets of a slot, at its place in the stream.
void ps2x_vu1parFeed(void *slot, void (*fn)(void *, const uint8_t *, uint32_t), void *user)
{
    vu1mt::Slot &s = *static_cast<vu1mt::Slot *>(slot);
    struct Fed
    {
        vu1mt::Slot &s;
        ~Fed()
        {
            s.fed.store(1u, std::memory_order_release);
            s.fed.notify_all();
        }
    } fed{s};
    for (uint32_t i = 0; i < 3000u && !s.done.load(std::memory_order_acquire); ++i)
        _mm_pause();
    while (!s.done.load(std::memory_order_acquire))
        s.done.wait(0u, std::memory_order_acquire);
    size_t at = 0;
    for (uint32_t size : s.kicks.sizes)
    {
        fn(user, s.kicks.bytes.data() + at, size);
        at += size;
    }
}
