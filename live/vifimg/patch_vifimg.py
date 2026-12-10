# patch_vifimg.py: PATH2 image continuations built in a reused buffer (claude-vifimg).
# Copies claude-vifbulk/ps2_vif1_interpreter.cpp here and patches it.
#
# When a texture upload (a GIF IMAGE transfer started by a VIF1 DIRECT) goes on in the next DIRECT,
# processVIF1Data wraps the continuing qwords in a new IMAGE tag: it made a new std::vector of
# 16 + payload bytes, zero-filled, wrote the tag, copied the payload, submitted it and freed it -
# about 3% of the VU1 worker in battle (the zero-fill alone 1.3%). The packet is now built in one
# thread_local buffer that only grows: no allocation and no zero-fill; the tag qword is written
# whole (its upper 8 bytes zero, as the zero-fill left them). The GIF arbiter copies or processes a
# packet before submitGifPacket returns, so the buffer is free again afterwards.
# PS2X_VIF_IMAGE_BUF: 1 (default) = on, 0 = new vector every time (as before), 2 = on plus a check
# that the packet is byte for byte what the old code built.
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-vifbulk' / 'ps2_vif1_interpreter.cpp').read_text(encoding='utf-8')
assert 'claude-vifimg' not in s

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep('''void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)
{''', '''// claude-vifimg (see patch_vifimg.py)
namespace
{
    int vifImageBufRead()
    {
        const char *v = std::getenv("PS2X_VIF_IMAGE_BUF");
        const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
        std::fprintf(stderr, "[vif-image] PATH2 image continuations %s (PS2X_VIF_IMAGE_BUF=%d)@@NL@@",
                     mode == 0 ? "in a new vector each (as before)" : mode == 2 ? "in a reused buffer, with check"
                                                                               : "in a reused buffer",
                     mode);
        return mode;
    }
    const int g_vifImageBuf = vifImageBufRead();
    thread_local std::vector<uint8_t> t_vifImageBuf;
    thread_local bool t_vifImageBusy = false;
    std::atomic<uint64_t> g_vifImageChecks{0}, g_vifImageBad{0};
}

void PS2Memory::processVIF1Data(const uint8_t *data, uint32_t sizeBytes)
{''')

rep('''                    const uint32_t imageQw = std::min<uint32_t>(m_vif1PendingPath2ImageQwc, qwCount);
                    std::vector<uint8_t> imagePacket(16u + static_cast<size_t>(imageQw) * 16u, 0u);
                    const uint64_t imageTag =
                        static_cast<uint64_t>(imageQw & 0x7FFFu) |
                        ((m_vif1PendingPath2ImageQwc == imageQw) ? (1ull << 15) : 0ull) |
                        (static_cast<uint64_t>(kGifFmtImage) << 58);
                    std::memcpy(imagePacket.data(), &imageTag, sizeof(imageTag));
                    std::memcpy(imagePacket.data() + 16u, data + pos, static_cast<size_t>(imageQw) * 16u);
                    submitGifPacket(GifPathId::Path2, imagePacket.data(), static_cast<uint32_t>(imagePacket.size()), true,
                                    m_vif1PendingPath2DirectHl);''', '''                    const uint32_t imageQw = std::min<uint32_t>(m_vif1PendingPath2ImageQwc, qwCount);
                    const uint64_t imageTag =
                        static_cast<uint64_t>(imageQw & 0x7FFFu) |
                        ((m_vif1PendingPath2ImageQwc == imageQw) ? (1ull << 15) : 0ull) |
                        (static_cast<uint64_t>(kGifFmtImage) << 58);
                    const size_t packetBytes = 16u + static_cast<size_t>(imageQw) * 16u;
                    if (g_vifImageBuf != 0 && !t_vifImageBusy) // claude-vifimg
                    {
                        t_vifImageBusy = true;
                        std::vector<uint8_t> &buf = t_vifImageBuf;
                        if (buf.size() < packetBytes)
                            buf.resize(std::max<size_t>(packetBytes, 64u * 1024u));
                        const uint64_t tagQw[2] = {imageTag, 0u};
                        std::memcpy(buf.data(), tagQw, 16u);
                        std::memcpy(buf.data() + 16u, data + pos, packetBytes - 16u);
                        if (g_vifImageBuf == 2)
                        {
                            std::vector<uint8_t> old(packetBytes, 0u);
                            std::memcpy(old.data(), &imageTag, sizeof(imageTag));
                            std::memcpy(old.data() + 16u, data + pos, packetBytes - 16u);
                            const uint64_t n = g_vifImageChecks.fetch_add(1) + 1u;
                            if (std::memcmp(old.data(), buf.data(), packetBytes) != 0 && g_vifImageBad.fetch_add(1) < 20u)
                                std::fprintf(stderr, "[vif-image] CHECK: packet %llu differs@@NL@@",
                                             static_cast<unsigned long long>(n));
                            if ((n & 0x3FFFu) == 0u)
                                std::fprintf(stderr, "[vif-image] check: %llu packets compared, %llu differ@@NL@@",
                                             static_cast<unsigned long long>(n),
                                             static_cast<unsigned long long>(g_vifImageBad.load()));
                        }
                        submitGifPacket(GifPathId::Path2, buf.data(), static_cast<uint32_t>(packetBytes), true,
                                        m_vif1PendingPath2DirectHl);
                        t_vifImageBusy = false;
                    }
                    else
                    {
                    std::vector<uint8_t> imagePacket(packetBytes, 0u);
                    std::memcpy(imagePacket.data(), &imageTag, sizeof(imageTag));
                    std::memcpy(imagePacket.data() + 16u, data + pos, static_cast<size_t>(imageQw) * 16u);
                    submitGifPacket(GifPathId::Path2, imagePacket.data(), static_cast<uint32_t>(imagePacket.size()), true,
                                    m_vif1PendingPath2DirectHl);
                    }''')
if '#include <atomic>' not in s:
    s = '#include <atomic>\n' + s
s = s.replace('@@NL@@', chr(92) + 'n')
(here / 'ps2_vif1_interpreter.cpp').write_text(s, encoding='utf-8')
print('patched')
