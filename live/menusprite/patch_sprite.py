# Writes GS_CPU_BACKEND.cpp: claude-gsbattle's CPU backend (the live one) where textured sprites
# with fst coordinates look up their texel columns, rows and filter weights from tables made once
# per draw, instead of working them out again for every pixel.
#
# The in-game menu (Triangle) draws a full-screen background effect several times per frame:
# palette sprites (T8H, T4HH) that read the frame buffer's alpha byte at half size with bilinear
# filtering, plus CT24 copies. Per pixel, fastras::drawSpriteFast did a float division, two
# float->fixed->float round trips, floor, four wrapCoord calls and four swizzled row lookups before
# the four texel reads. Measured offline: about 100 ns per pixel, and the menu ran at ~12 fps.
#
# Every one of those values depends only on the pixel's column (u side) or only on its row (v side).
# The tables are filled with the same expressions in the same order (same float operations), so
# each pixel ends up with the same texel coordinates and weights as before. The texel reads keep
# their order (c00, c10, c01, c11, with the same skips), so a serial draw's texture page cache sees
# the same lookups. Combine and pixel write are unchanged. PS2X_GS_SPRITE_TAB=0 = per pixel (old).
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gsbattle' / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
assert 'claude-menusprite' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''    // claude-titletri: fast T4HH/T4HL sampling (PS2X_GS_T4_FAST=0 turns it off).''',
    '''    // claude-menusprite: per-draw texel tables for fst sprites (PS2X_GS_SPRITE_TAB=0 turns it off).
    inline const bool g_spriteTab = []
    {
        const char *v = std::getenv("PS2X_GS_SPRITE_TAB");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-sprite] sprite texel tables %s\\n", enabled ? "on" : "off (PS2X_GS_SPRITE_TAB=0)");
        return enabled;
    }();

    // claude-titletri: fast T4HH/T4HL sampling (PS2X_GS_T4_FAST=0 turns it off).''')

# point() through a given texture row (same pixel index, same reads).
sub('''        __forceinline uint32_t point(int sampleU, int sampleV) const
        {
            const uint32_t pixel = row32(g_pageC32, tbp, tbw, static_cast<uint32_t>(sampleV)).pixel(static_cast<uint32_t>(sampleU));''',
    '''        __forceinline Row32 texRow(int sampleV) const
        {
            return row32(g_pageC32, tbp, tbw, static_cast<uint32_t>(sampleV));
        }

        __forceinline uint32_t point(int sampleU, int sampleV) const
        {
            return pointRow(texRow(sampleV), sampleU);
        }

        // claude-menusprite: point() with the texture row already looked up.
        __forceinline uint32_t pointRow(const Row32 &row, int sampleU) const
        {
            const uint32_t pixel = row.pixel(static_cast<uint32_t>(sampleU));''')

sub('''            const int firstY = lastSampleOnly ? drawY1 : drawY0;''',
    '''            // claude-menusprite (see patch_sprite.py): fst sprites through per-draw column/row tables.
            if constexpr (kTex >= 2)
            {
                constexpr int kTabMax = 4096;
                if (g_spriteTab && state.prim.fst && !lastSampleOnly && drawX1 - drawX0 < kTabMax)
                {
                    struct Tap
                    {
                        int c0, c1;
                        float f;
                    };
                    const bool lin = sampler.linear;
                    // Sampler::sample's coordinate work for one axis, from the per-pixel loop's expressions.
                    auto tapOf = [lin](int p, int unclipped0, float span, float a0, float a1, int size, uint8_t mode,
                                       uint16_t rmin, uint16_t rmax) [[msvc::forceinline]] -> Tap
                    {
                        const float t = (static_cast<float>(p - unclipped0) + 0.5f) / span;
                        const float texF = a0 + (a1 - a0) * t;
                        const int fixed = static_cast<int>((texF * 16.0f) + 0.5f);
                        const uint16_t s16 = static_cast<uint16_t>(clampInt(fixed, 0, 0xFFFF));
                        const float texS = static_cast<float>(s16) / 16.0f;
                        if (!lin)
                            return {wrapCoord(static_cast<int>(texS), size, mode, rmin, rmax), 0, 0.0f};
                        const float sf = texS - 0.5f;
                        const int i0 = static_cast<int>(std::floor(sf));
                        const float f = sf - static_cast<float>(i0);
                        return {wrapCoord(i0, size, mode, rmin, rmax), wrapCoord(i0 + 1, size, mode, rmin, rmax), f};
                    };
                    thread_local std::array<Tap, kTabMax> colTap;
                    for (int x = drawX0; x <= drawX1; ++x)
                        colTap[static_cast<size_t>(x - drawX0)] =
                            tapOf(x, unclippedX0, spriteW, u0f, u1f, texW, sampler.wrapU, sampler.minU, sampler.maxU);
                    for (int y = drawY0; y <= drawY1; ++y)
                    {
                        if (!rowIsMine(y))
                            continue;
                        writer.beginRow(y);
                        const Tap rt = tapOf(y, unclippedY0, spriteH, v0f, v1f, texH, sampler.wrapV, sampler.minV, sampler.maxV);
                        const Row32 row0 = sampler.texRow(rt.c0);
                        const Row32 row1 = sampler.texRow(rt.c1);
                        const Tap *ct = colTap.data();
                        for (int x = drawX0; x <= drawX1; ++x, ++ct)
                        {
                            uint32_t texel;
                            if (!lin)
                                texel = sampler.pointRow(row0, ct->c0);
                            else
                            {
                                // Sampler::sample's taps, in its order and with its skips.
                                const uint32_t c00 = sampler.pointRow(row0, ct->c0);
                                const uint32_t c10 = ct->c1 == ct->c0 ? c00 : sampler.pointRow(row0, ct->c1);
                                const uint32_t c01 = rt.c1 == rt.c0 ? c00 : sampler.pointRow(row1, ct->c0);
                                const uint32_t c11 = ct->c1 == ct->c0 ? c01 : (rt.c1 == rt.c0 ? c10 : sampler.pointRow(row1, ct->c1));
                                texel = bilinear(c00, c10, c01, c11, ct->f, rt.f);
                            }
                            const uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                            const uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                            const uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                            const uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);
                            const TextureCombineResult color = combine(tex, r, g, b, a, tr, tg, tb, ta);
                            writer.write(x, writer.zAddr(x), z1, color.r, color.g, color.b, color.a, v1.fog, false);
                        }
                    }
                    return;
                }
            }

            const int firstY = lastSampleOnly ? drawY1 : drawY0;''')

(here / 'GS_CPU_BACKEND.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'GS_CPU_BACKEND.cpp')
