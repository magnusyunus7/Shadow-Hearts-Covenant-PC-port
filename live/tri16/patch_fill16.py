# patch_fill16.py (after patch_tri16.py): plain-colour sprites on CT16 buffers and CT16 uploads, 16 pixels at a time.
p='GS_CPU_BACKEND.cpp'; s=open(p,encoding='utf-8',newline='').read()
crlf='\r\n' in s; s=s.replace('\r\n','\n')
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a[:90]); s=s.replace(a,b)
rep('''    inline bool simdTablesMatch()
    {''','''    // One row of a CT16 buffer (claude-tri16 layout). idx(x) = halfword index of column x.
    struct Row16
    {
        uint32_t base, page;
        Row16(uint32_t block, uint32_t bw, uint32_t y)
            : base((block & 31u) * 128u + static_cast<uint32_t>(kSwz16CY[y & 7u] + kSwz16BY[(y >> 3) & 7u])),
              page((block >> 5) + (y >> 6) * bw) {}
        uint32_t group(uint32_t x) const { return (page + (x >> 6)) * 4096u + base + static_cast<uint32_t>(kSwz16BX[(x >> 4) & 3u]); }
        uint32_t idx(uint32_t x) const { return group(x) + static_cast<uint32_t>(kSwz16CX[x & 7u]) + ((x >> 3) & 1u); }
    };

    // Byte range of a CT16 rectangle, whole pages (bufferRange with 64-row pages).
    inline bool range16(uint32_t block, uint32_t bw, uint32_t x1, uint32_t y0, uint32_t y1, uint64_t &lo, uint64_t &hi)
    {
        return bufferRange(block, bw, x1, y0 >> 1, y1 >> 1, lo, hi);
    }

    // n halfwords of in (or the one value, kFill) to columns x.. of a row that does not wrap past the end of VRAM.
    template <bool kFill>
    inline void writeRow16(const Row16 &row, uint8_t *vram, uint32_t x, uint32_t n, const uint8_t *in, uint16_t value)
    {
        auto one = [&](uint32_t i) [[msvc::forceinline]]
        {
            uint16_t v = value;
            if constexpr (!kFill)
                std::memcpy(&v, in + i * 2u, 2);
            std::memcpy(vram + row.idx(x + i) * 2u, &v, 2);
        };
        uint32_t i = 0;
        for (const uint32_t head = std::min(n, (16u - (x & 15u)) & 15u); i < head; ++i)
            one(i);
        const __m128i fill = _mm_set1_epi16(static_cast<short>(value));
        for (; i + 16u <= n; i += 16u)
        {
            uint8_t *const p = vram + row.group(x + i) * 2u;
            __m128i a = fill, b = fill;
            if constexpr (!kFill)
            {
                const __m128i l = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in + i * 2u));
                const __m128i h = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in + i * 2u + 16u));
                a = _mm_unpacklo_epi16(l, h);
                b = _mm_unpackhi_epi16(l, h);
            }
            _mm_storel_epi64(reinterpret_cast<__m128i *>(p), a);
            _mm_storel_epi64(reinterpret_cast<__m128i *>(p + 16), _mm_unpackhi_epi64(a, a));
            _mm_storel_epi64(reinterpret_cast<__m128i *>(p + 32), b);
            _mm_storel_epi64(reinterpret_cast<__m128i *>(p + 48), _mm_unpackhi_epi64(b, b));
        }
        for (; i < n; ++i)
            one(i);
    }

    inline bool simdTablesMatch()
    {''')
# bufferRange must be declared before range16
rep('''    // One row of a CT16 buffer (claude-tri16 layout).''','''    inline bool bufferRange(uint32_t baseBlock, uint32_t bw, uint32_t x1, uint32_t y0, uint32_t y1, uint64_t &lo, uint64_t &hi);

    // One row of a CT16 buffer (claude-tri16 layout).''')
rep('''    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;

    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
''','''    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;

    // claude-tri16: a plain-colour sprite on a CT16 buffer (the battle-entry shatter clears three of
    // them every frame): every pixel gets the same colour and depth, so no WritePixel per pixel.
    if (ctx.frame.psm == GS_PSM_CT16 && m_vram && !state.prim.tme && !state.prim.abe && !state.prim.fge && ctx.frame.fbmsk == 0u &&
        ((ctx.test >> 14) & 1u) == 0u && drawX0 >= 0 && drawY0 >= 0 && fastras::tri16())
    {
        const bool zte = (ctx.test & (1ull << 16)) != 0u;
        const PixelWriteMask mask = classifyAlphaTest(ctx.test, a, static_cast<uint8_t>(ctx.frame.psm));
        const bool writeZ = zte && mask.writeDepth && !ctx.zbuf.zmask;
        const bool z24 = ctx.zbuf.psm == GS_PSM_Z24;
        const u32 fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        const u32 zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
        const u32 fbw = std::max<u32>(ctx.frame.fbw, 1u);
        uint64_t fLo = 0, fHi = 0, zLo = 0, zHi = 0;
        if ((!zte || ((ctx.test >> 17) & 3u) == 1u) && mask.writeRgb && mask.writeAlpha && (!writeZ || z24 || ctx.zbuf.psm == GS_PSM_Z32) &&
            fastras::range16(fbp, fbw, static_cast<uint32_t>(drawX1), static_cast<uint32_t>(drawY0), static_cast<uint32_t>(drawY1), fLo, fHi) &&
            (!writeZ || (fastras::bufferRange(zbp, fbw, static_cast<uint32_t>(drawX1), static_cast<uint32_t>(drawY0), static_cast<uint32_t>(drawY1), zLo, zHi) &&
                         (zHi <= fLo || fHi <= zLo))))
        {
            const uint8_t fa = (ctx.fba & 0x1ull) != 0ull ? static_cast<uint8_t>(a | 0x80u) : a;
            const uint16_t pixel = Rgba8888ToRgba5551(pack32(r, g, b, fa));
            const uint32_t n = static_cast<uint32_t>(drawX1 - drawX0 + 1);
            for (int y = nextMyRow(drawY0); y <= drawY1; y = nextMyRow(y + 1))
            {
                fastras::writeRow16<true>(fastras::Row16(fbp, fbw, static_cast<uint32_t>(y)), m_vram, static_cast<uint32_t>(drawX0), n, nullptr, pixel);
                if (writeZ)
                {
                    const fastras::Row32 zr = fastras::row32(fastras::g_pageZ32, zbp, fbw, static_cast<uint32_t>(y));
                    for (uint32_t x = static_cast<uint32_t>(drawX0); x <= static_cast<uint32_t>(drawX1); ++x)
                    {
                        uint8_t *const p = m_vram + zr.byteAddr(x);
                        fastras::store32(p, z24 ? (fastras::load32(p) & 0xFF000000u) | (z1 & 0x00FFFFFFu) : z1);
                    }
                }
            }
            return;
        }
    }

    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
''')
rep('''                if (sizeBytes - offset < 2u)
                    return;
                uint16_t value = 0u;
''','''                if (sizeBytes - offset < 2u)
                    return;
                // claude-tri16: the pixels up to the end of this row (short of the transfer's last one) in one go.
                if (dpsm == GS_PSM_CT16 && m_transferState.x < rowEnd && m_transferState.copiedPixels + 1u < m_transferState.totalPixels && fastras::tri16())
                {
                    const uint32_t n = std::min({rowEnd - m_transferState.x, m_transferState.totalPixels - m_transferState.copiedPixels - 1u, (sizeBytes - offset) / 2u});
                    uint64_t lo = 0, hi = 0;
                    if (fastras::range16(dbp, dbw, m_transferState.x + n - 1u, m_transferState.y, m_transferState.y, lo, hi))
                    {
                        fastras::writeRow16<false>(fastras::Row16(dbp, dbw, m_transferState.y), m_vram, m_transferState.x, n, data + offset, 0u);
                        offset += n * 2u;
                        advancePixel(n);
                        break;
                    }
                }
                uint16_t value = 0u;
''')
open(p,'w',encoding='utf-8',newline='').write(s.replace('\n','\r\n') if crlf else s)
print('patched')
