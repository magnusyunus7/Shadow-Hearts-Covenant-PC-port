# patch_gifdirect.py: GIF packets passed on without a copy (claude-gifdirect). Copies
# claude-gifpool/ps2_gif_arbiter.cpp here and patches it.
#
# Every PATH1 (VU1 XGKICK) and PATH2 (VIF1 DIRECT/DIRECTHL) packet comes in through
# PS2Memory::submitGifPacket with drainImmediately = true: GifArbiter::submit copies the packet into
# its queue, and drain() runs straight after (nothing in between), sorts the queue and hands each
# packet to the process function. When the queue was empty before such a packet, the drain sees only
# that packet: the copy is handed on and dropped. Now submit hands the caller's bytes on directly
# in that case (16-byte aligned data only, like the copy) and the following drain finds an empty
# queue. Same bytes, same order, same thread. PATH3 packets (queued without a drain) are copied as
# before. On the MTVU worker that copy was about 3.5% of its busy time in battle.
# PS2X_GIF_DIRECT: 1 (default) = on, 0 = copy every packet (as before), 2 = on plus a check that
# every direct packet's drain comes before the next submit on that thread.
from pathlib import Path

here = Path(__file__).resolve().parent
src = here.parent / 'claude-gifpool' / 'ps2_gif_arbiter.cpp'
s = src.read_text(encoding='utf-8')
assert 'claude-gifdirect' not in s

old = '''GifArbiter::GifArbiter(ProcessPacketFn processFn)'''
assert s.count(old) == 1
s = s.replace(old, '''// claude-gifdirect (see patch_gifdirect.py)
namespace
{
    int gifDirectRead()
    {
        const char *v = std::getenv("PS2X_GIF_DIRECT");
        const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
        std::fprintf(stderr, "[gif-direct] PATH1/PATH2 packets %s (PS2X_GIF_DIRECT=%d)@@NL@@",
                     mode == 0 ? "copied as before" : mode == 2 ? "passed on without a copy, with check" : "passed on without a copy", mode);
        return mode;
    }
    const int g_gifDirect = gifDirectRead();
    thread_local const void *t_directPending = nullptr; // check mode: arbiter whose drain is due
    thread_local uint64_t t_directCount = 0u, t_directBad = 0u, t_directUnaligned = 0u;
    void gifDirectReport()
    {
        std::fprintf(stderr, "[gif-direct] check: %llu packets passed on without a copy, %llu unaligned (copied), %llu submits before the drain@@NL@@",
                     static_cast<unsigned long long>(t_directCount), static_cast<unsigned long long>(t_directUnaligned),
                     static_cast<unsigned long long>(t_directBad));
    }
}

GifArbiter::GifArbiter(ProcessPacketFn processFn)''')

old = '''    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    GifArbiterPacket pkt;'''
assert s.count(old) == 1
s = s.replace(old, '''    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    if (g_gifDirect != 0) // claude-gifdirect
    {
        if (g_gifDirect == 2 && t_directPending == this && ++t_directBad <= 20u)
            std::fprintf(stderr, "[gif-direct] CHECK: submit before the drain of a direct packet@@NL@@");
        if ((pathId == GifPathId::Path1 || pathId == GifPathId::Path2) && m_queue.empty())
        {
            if ((reinterpret_cast<uintptr_t>(data) & 15u) == 0u)
            {
                if (g_gifDirect == 2)
                {
                    t_directPending = this;
                    if ((++t_directCount & ((1ull << 20) - 1u)) == 0u)
                        gifDirectReport();
                }
                m_processFn(data, sizeBytes);
                return;
            }
            if (g_gifDirect == 2 && (++t_directUnaligned & 0xFFFFu) == 1u)
                gifDirectReport();
        }
    }

    GifArbiterPacket pkt;''')

old = '''void GifArbiter::drain()
{
    if (!m_processFn)
        return;
'''
assert s.count(old) == 1
s = s.replace(old, '''void GifArbiter::drain()
{
    if (g_gifDirect == 2 && t_directPending == this) // claude-gifdirect check
        t_directPending = nullptr;
    if (!m_processFn)
        return;
''')
s = s.replace('@@NL@@', chr(92) + 'n')
(here / 'ps2_gif_arbiter.cpp').write_text(s, encoding='utf-8')
print('patched')
