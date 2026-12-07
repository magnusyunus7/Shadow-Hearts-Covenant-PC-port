# Writes ps2_gif_arbiter.cpp: the runtime's GIF arbiter (C:\shc\port\ps2xRuntime\src\lib\gs) where
# packet buffers are reused instead of allocated and freed for every packet.
#
# Play profile (gsbattle build, in-game cutscenes and busy areas, VU1-bound): the VU1 worker spends
# about 1.9% of its time in the Windows heap for GifArbiter::submit, which copies every GIF packet
# into a new std::vector that drain() frees right after processing it. Finished buffers now go to a
# small per-thread free list (at most 64 buffers, each kept only up to 1 MB) and the next submit on
# that thread takes one from it. The packets, their bytes and their order are unchanged. The class
# layout (header) is unchanged; the object is linked ahead of ps2_runtime.lib, so the library copy is
# not used. PS2X_GIF_POOL=0 = allocate every time (old).
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path(r'C:\shc\port\ps2xRuntime\src\lib\gs\ps2_gif_arbiter.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''#include <algorithm>
#include <cstring>
''', '''#include <algorithm>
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
            std::fprintf(stderr, "[gif-pool] GIF packet buffers %s\\n", enabled ? "reused" : "allocated for every packet (PS2X_GIF_POOL=0)");
            return enabled;
        }();
        return on;
    }
    constexpr size_t kGifPoolMax = 64u;
    constexpr size_t kGifPoolKeepBytes = 1u << 20;
    thread_local std::vector<std::vector<uint8_t>> t_gifPool;
}
''')

sub('''    pkt.data.resize(sizeBytes);
    std::memcpy(pkt.data.data(), data, sizeBytes);''',
    '''    if (gifPoolOn() && !t_gifPool.empty())
    {
        pkt.data = std::move(t_gifPool.back());
        t_gifPool.pop_back();
    }
    pkt.data.resize(sizeBytes);
    std::memcpy(pkt.data.data(), data, sizeBytes);''')

sub('''            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));
        }
    }
    m_queue.clear();''',
    '''            m_processFn(pkt.data.data(), static_cast<uint32_t>(pkt.data.size()));
        }
    }
    if (gifPoolOn())
        for (auto &pkt : m_queue)
            if (t_gifPool.size() < kGifPoolMax && pkt.data.capacity() != 0u && pkt.data.capacity() <= kGifPoolKeepBytes)
                t_gifPool.push_back(std::move(pkt.data));
    m_queue.clear();''')

(here / 'ps2_gif_arbiter.cpp').write_text(src, encoding='utf-8')
print('wrote ps2_gif_arbiter.cpp (GIF packet buffer pool)')
