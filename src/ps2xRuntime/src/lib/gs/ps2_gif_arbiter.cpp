#include "runtime/gs/ps2_gif_arbiter.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// claude-gifpool (see patch_gifpool.py)
namespace
{
    bool gifPoolOn()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GIF_POOL");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gif-pool] GIF packet buffers %s\n", enabled ? "reused" : "allocated for every packet (PS2X_GIF_POOL=0)");
            return enabled;
        }();
        return on;
    }
    constexpr size_t kGifPoolMax = 64u;
    constexpr size_t kGifPoolKeepBytes = 1u << 20;
    thread_local std::vector<std::vector<uint8_t>> t_gifPool;
}

// claude-gifdirect (see patch_gifdirect.py)
namespace
{
    int gifDirectRead()
    {
        const char *v = std::getenv("PS2X_GIF_DIRECT");
        const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
        std::fprintf(stderr, "[gif-direct] PATH1/PATH2 packets %s (PS2X_GIF_DIRECT=%d)\n",
                     mode == 0 ? "copied as before" : mode == 2 ? "passed on without a copy, with check" : "passed on without a copy", mode);
        return mode;
    }
    const int g_gifDirect = gifDirectRead();
    thread_local const void *t_directPending = nullptr; // check mode: arbiter whose drain is due
    thread_local uint64_t t_directCount = 0u, t_directBad = 0u, t_directUnaligned = 0u;
    void gifDirectReport()
    {
        std::fprintf(stderr, "[gif-direct] check: %llu packets passed on without a copy, %llu unaligned (copied), %llu submits before the drain\n",
                     static_cast<unsigned long long>(t_directCount), static_cast<unsigned long long>(t_directUnaligned),
                     static_cast<unsigned long long>(t_directBad));
    }
}

GifArbiter::GifArbiter(ProcessPacketFn processFn)
    : m_processFn(std::move(processFn))
{
}

bool GifArbiter::isImagePacket(const uint8_t *data, uint32_t sizeBytes)
{
    if (!data || sizeBytes < 16u)
        return false;

    uint64_t tagLo = 0;
    std::memcpy(&tagLo, data, sizeof(tagLo));
    const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
    // FLG=3 ("disabled" in the GS manual) behaves exactly like IMAGE: NLOOP qwords of image data.
    return flg == 2u || flg == 3u;
}

void GifArbiter::submit(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool path2DirectHl)
{
    if (!data || sizeBytes < 16 || !m_processFn)
        return;

    if (g_gifDirect != 0) // claude-gifdirect
    {
        if (g_gifDirect == 2 && t_directPending == this && ++t_directBad <= 20u)
            std::fprintf(stderr, "[gif-direct] CHECK: submit before the drain of a direct packet\n");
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

    GifArbiterPacket pkt;
    pkt.pathId = pathId;
    pkt.path2DirectHl = (pathId == GifPathId::Path2) && path2DirectHl;
    pkt.path3Image = (pathId == GifPathId::Path3) && isImagePacket(data, sizeBytes);
    if (gifPoolOn() && !t_gifPool.empty())
    {
        pkt.data = std::move(t_gifPool.back());
        t_gifPool.pop_back();
    }
    pkt.data.resize(sizeBytes);
    std::memcpy(pkt.data.data(), data, sizeBytes);
    m_queue.push_back(std::move(pkt));
}

void GifArbiter::drain()
{
    if (g_gifDirect == 2 && t_directPending == this) // claude-gifdirect check
        t_directPending = nullptr;
    if (!m_processFn)
        return;

    std::stable_sort(m_queue.begin(), m_queue.end(),
                     [](const GifArbiterPacket &a, const GifArbiterPacket &b)
                     {
                         // DIRECTHL cannot preempt PATH3 IMAGE transfers.
                         if (a.path2DirectHl != b.path2DirectHl || a.path3Image != b.path3Image)
                         {
                             if (a.path3Image && b.path2DirectHl)
                                 return true;
                             if (a.path2DirectHl && b.path3Image)
                                 return false;
                         }
                         return pathPriority(a.pathId) < pathPriority(b.pathId);
                     });

    for (size_t i = 0; i < m_queue.size(); ++i)
    {
        auto &pkt = m_queue[i];
        if (!pkt.data.empty())
        {
            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));
        }
    }
    if (gifPoolOn())
        for (auto &pkt : m_queue)
            if (t_gifPool.size() < kGifPoolMax && pkt.data.capacity() != 0u && pkt.data.capacity() <= kGifPoolKeepBytes)
                t_gifPool.push_back(std::move(pkt.data));
    m_queue.clear();
}

uint8_t GifArbiter::pathPriority(GifPathId id)
{
    return static_cast<uint8_t>(id);
}
