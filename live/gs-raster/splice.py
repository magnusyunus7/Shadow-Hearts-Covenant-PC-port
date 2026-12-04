from pathlib import Path
src = Path('GS_CPU_BACKEND.orig.cpp').read_text()
lines = src.split('\n')
# DrawTriangle: from 'void GSCpuBackend::DrawTriangle' to line before 'void GSCpuBackend::DrawLine'
s = next(i for i,l in enumerate(lines) if l.startswith('void GSCpuBackend::DrawTriangle('))
e = next(i for i,l in enumerate(lines) if l.startswith('void GSCpuBackend::DrawLine('))
new = Path('drawtri.inc').read_text().rstrip('\n').split('\n') + ['']
lines[s:e] = new
src = '\n'.join(lines)
helpers = Path('fast_helpers.inc').read_text() + Path('tri_fast.inc').read_text() + Path('sprite_fast_fn.inc').read_text()
anchor = '\nnamespace\n{\n    static constexpr uint32_t kDefaultDisplayWidth'
assert src.count(anchor) == 1
src = src.replace(anchor, '\n' + helpers + anchor)
old = '{ InitLookupTables(); });'
assert src.count(old) == 1
src = src.replace(old, '{ InitLookupTables(); fastras::initTables(); });')
old = '''    GSMem::TexturePageCache &cache = t_textureCache ? *t_textureCache : m_texturePageCache;
    return GSMem::ReadTexture(cache, m_vram, psm, base, bw, x, y);'''
assert src.count(old) == 1
src = src.replace(old, '''    // claude-gsraster: parallel runs never sample pages written earlier in the
    // run (the frontend joins first), so their page cache always holds what
    // VRAM holds; read VRAM directly instead of copying 8 KB pages on every
    // miss. The serial path keeps its cache (it can lag VRAM until TEXFLUSH).
    if (t_textureCache && fastras::enabled())
        return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);
    GSMem::TexturePageCache &cache = t_textureCache ? *t_textureCache : m_texturePageCache;
    return GSMem::ReadTexture(cache, m_vram, psm, base, bw, x, y);''')
if '#include <type_traits>' not in src:
    src = src.replace('#include <stdexcept>', '#include <stdexcept>\n#include <type_traits>\n#include <thread>\n#include <mutex>')
# sprite fast path
s3 = src.index('void GSCpuBackend::DrawSprite(')
anchor = '    const GSDrawState &state = batch.state;' + chr(10)
k = src.index(anchor, s3)
src = src[:k] + Path('sprite_hook.inc').read_text().lstrip(chr(10)) + chr(10) + src[k:]
# band shift
old = '''        return t_rowCount <= 1u || (static_cast<uint32_t>(y >> 4) % t_rowCount) == t_rowIndex;'''
assert src.count(old) == 1
src = src.replace(old, '''        return t_rowCount <= 1u || (static_cast<uint32_t>(y >> t_bandShift) % t_rowCount) == t_rowIndex;''')
old = '''    inline bool rowIsMine(int y)'''
src = src.replace(old, '''    // claude-gsraster: band height (1 << shift rows) for the parallel row split;
    // PS2X_GS_BAND_SHIFT; default 2 (4-row bands: better balance across the
    // threads than the old 16 rows, still whole 64-byte lines per thread), or 4
    // (16 rows, as before) with PS2X_GS_FASTRAST=0. Each pixel still has
    // exactly one owner thread, so the output does not depend on it.
    int bandShiftSetting()
    {
        const char *f = std::getenv("PS2X_GS_FASTRAST");
        const int def = (f && f[0] == '0') ? 4 : 2;
        const char *v = std::getenv("PS2X_GS_BAND_SHIFT");
        const int s = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : def;
        return s < 0 ? 0 : s > 8 ? 8 : s;
    }
    const int t_bandShift = bandShiftSetting();

    inline bool rowIsMine(int y)''', 1)
# upload
s2 = src.index('void GSCpuBackend::UploadImage(')
e2 = src.index('void GSCpuBackend::PerformLocalToLocalTransfer(')
src = src[:s2] + Path('upload.inc').read_text().rstrip(chr(10)) + chr(10) + chr(10) + src[e2:]
# clut
old = '        const uint32_t raw = ReadTextureVramUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, sourceX, sourceY); '
assert src.count(old) == 1
src = src.replace(old, '''        uint32_t raw;
        if (clutFast)
        {
            // claude-gsraster: same read as ReadTextureVramUnlocked, swizzle computed inline.
            const uint32_t byteAddr = fastras::row32(fastras::g_pageC32, tex0.cbp, sourceWidth, sourceY).byteAddr(sourceX);
            if (clutPage == nullptr || (byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u)) != clutPageBase)
            {
                // One cache lookup per page: Resolve returns the same page copy
                // (and leaves the cache in the same state) for every address in
                // the page until the next miss, which only another page causes.
                clutPageBase = byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u);
                clutPage = (clutDirect ? m_vram + byteAddr : clutCache.Resolve(m_vram, byteAddr)) - (byteAddr - clutPageBase);
            }
            raw = fastras::load32(clutPage + (byteAddr - clutPageBase));
            if (tex0.cpsm == GS_PSM_CT24)
                raw &= 0x00FFFFFFu;
        }
        else
        {
            raw = ReadTextureVramUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, sourceX, sourceY);
        }''')
old = '''    for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
    {
        uint32_t sourceX = 0u;'''
assert src.count(old) == 1
src = src.replace(old, '''    const bool clutFast = m_vram && fastras::enabled() && (tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24);
    const bool clutDirect = t_textureCache != nullptr;
    GSMem::TexturePageCache &clutCache = t_textureCache ? *t_textureCache : m_texturePageCache;
    const uint8_t *clutPage = nullptr;
    uint32_t clutPageBase = 0u;
    for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
    {
        uint32_t sourceX = 0u;''')
# forceinline combine
# GPU sprite size floor (PS2X_GS_GPU_MIN_PIXELS; default 0 = every sprite the GPU path takes)
src = src.replace('std::optional<SpriteDraw> prepareGpuSprite(const GSPrimitiveBatch& batch)\n{', 'static std::optional<SpriteDraw> prepareGpuSpriteAll(const GSPrimitiveBatch& batch)\n{', 1)
src += """
// claude-gsraster: PS2X_GS_GPU_MIN_PIXELS=N leaves sprites smaller than N pixels
// to the CPU rasteriser (same pixels either way); default 0 = as before.
std::optional<SpriteDraw> prepareGpuSprite(const GSPrimitiveBatch& batch)
{
    static const uint64_t minPixels = []
    {
        const char *v = std::getenv("PS2X_GS_GPU_MIN_PIXELS");
        return v ? std::strtoull(v, nullptr, 0) : 0ull;
    }();
    std::optional<SpriteDraw> job = prepareGpuSpriteAll(batch);
    if (job && minPixels != 0u && static_cast<uint64_t>(job->params.width) * job->params.height < minPixels)
        return std::nullopt;
    return job;
}
"""
Path('GS_CPU_BACKEND.cpp').write_text(src)
print('ok')
