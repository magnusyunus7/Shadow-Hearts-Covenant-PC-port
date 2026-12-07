# Writes GS_CPU_BACKEND.cpp: claude-t4upload's CPU backend (the live one) with claude-clutfast's faster CLUT load.
#
# Field profile (gsasync2 build): the GS thread loads a CLUT about 2000 times per frame (the game sets
# CLD=1 on almost every draw), 8.6% of its time, and that work sits between a fence and the next
# posted run, so the draw helpers wait for it. For CSM1 32-bit CLUTs each load computed the swizzled
# VRAM address of all 256 entries. The addresses only depend on CBP: they are now computed once per
# CBP (per thread) and reused while the CLUT stays inside one 8 KB page. Same page reads, same
# page-cache use, same values. PS2X_GS_CLUT_FAST=0 turns it off.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-t4upload' / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''    const bool clutFast = m_vram && fastras::enabled() && (tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24);
    const bool clutDirect = t_textureCache != nullptr;
    GSMem::TexturePageCache &clutCache = t_textureCache ? *t_textureCache : m_texturePageCache;''',
    '''    const bool clutFast = m_vram && fastras::enabled() && (tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24);
    const bool clutDirect = t_textureCache != nullptr;
    GSMem::TexturePageCache &clutCache = t_textureCache ? *t_textureCache : m_texturePageCache;

    // claude-clutfast: CSM1 entry addresses depend only on CBP; keep them per thread.
    static const int s_clutMode = []
    {
        const char *v = std::getenv("PS2X_GS_CLUT_FAST");
        const int mode = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : 1;
        std::fprintf(stderr, "[gs-clut] CLUT load mode %d (0 = old, 1 = precomputed addresses, 2 = also read VRAM, no page copy)\\n", mode);
        return mode;
    }();
    if (clutFast && tex0.csm == 0u && s_clutMode != 0)
    {
        thread_local uint32_t t_cbp = UINT32_MAX;
        thread_local bool t_onePage = false;
        thread_local uint32_t t_pageBase = 0u;
        thread_local std::array<uint16_t, 256> t_offset{};
        const uint32_t cbp = static_cast<uint32_t>(tex0.cbp);
        if (t_cbp != cbp)
        {
            t_onePage = true;
            for (uint32_t entry = 0; entry < 256u; ++entry)
            {
                const uint32_t sourceIndex = swizzleClutIndexCSM1(entry);
                const uint32_t byteAddr = fastras::row32(fastras::g_pageC32, cbp, 1u, sourceIndex >> 4u).byteAddr(sourceIndex & 0x0Fu);
                const uint32_t base = byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u);
                if (entry == 0u)
                    t_pageBase = base;
                else if (base != t_pageBase)
                    t_onePage = false;
                t_offset[entry] = static_cast<uint16_t>(byteAddr - base);
            }
            t_cbp = cbp;
        }
        if (t_onePage)
        {
            // The first entry read decides the page, exactly as the loop below does.
            const uint32_t firstAddr = t_pageBase + t_offset[firstEntry];
            const uint8_t *page;
            if (clutDirect)
                page = m_vram + t_pageBase;
            else if (s_clutMode >= 2)
            {
                // Mode 2: read VRAM itself instead of copying the page into the GS thread's
                // one-page cache, and drop that cache so later reads copy fresh pages.
                clutCache.Invalidate();
                page = m_vram + t_pageBase;
            }
            else
                page = clutCache.Resolve(m_vram, firstAddr) - t_offset[firstEntry];
            const uint32_t mask = tex0.cpsm == GS_PSM_CT24 ? 0x00FFFFFFu : 0xFFFFFFFFu;
            for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
            {
                const uint32_t raw = fastras::load32(page + t_offset[entry]) & mask;
                const uint32_t destination = (loadCsm1Suffix ? entry : destinationBase + entry) & 0x0FFu;
                m_clut[destination] = static_cast<uint16_t>(raw & 0xFFFFu);
                m_clut[destination + 256u] = static_cast<uint16_t>(raw >> 16u);
            }
            return;
        }
    }''')

(here / 'GS_CPU_BACKEND.cpp').write_text(src, encoding='utf-8')
print('wrote GS_CPU_BACKEND.cpp')


# --- claude-gsbattle: parallel T8H/T4 upload threshold (PS2X_GS_UPLOAD_PAR_MIN, default 16384; was 65536) ---
src = (here / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
old = '        if (rows * rrw >= 65536u && UploadPool::get().threads() != 0u)\n'
assert src.count(old) == 1
src = src.replace(old, '''        static const uint32_t s_parMin = []
        {
            const char *v = std::getenv("PS2X_GS_UPLOAD_PAR_MIN");
            const uint32_t n = v && *v ? static_cast<uint32_t>(std::strtoul(v, nullptr, 0)) : 16384u;
            std::fprintf(stderr, "[gs-upload] palette-format uploads of %u+ pixels written by several threads\\n", n);
            return n;
        }();
        if (rows * rrw >= s_parMin && UploadPool::get().threads() != 0u)
''')
(here / 'GS_CPU_BACKEND.cpp').write_text(src, encoding='utf-8')
print('patched upload threshold')


# --- claude-gsbattle: sprites under 65536 pixels drawn by the CPU helpers (PS2X_GS_GPU_MIN_PIXELS) ---
# The GS thread waits for every GPU sprite (submit + fence, ~24% of it in the battle replay). Small
# sprites are cheaper on the helpers, which run beside other queued work. Same pixels either way
# (checked: 54/54 captures). Timed 0/4096/16384/32768/65536/131072/400000: 65536 best overall.
# PS2X_GS_GPU_MIN_PIXELS=0 sends every sprite to the GPU again.
src = (here / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
old = '        return v ? std::strtoull(v, nullptr, 0) : 0ull;\n'
assert src.count(old) == 1
src = src.replace(old, '        return v ? std::strtoull(v, nullptr, 0) : 65536ull; // claude-gsbattle: was 0\n')
(here / 'GS_CPU_BACKEND.cpp').write_text(src, encoding='utf-8')
print('patched GPU sprite minimum')
