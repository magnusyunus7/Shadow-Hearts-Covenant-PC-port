
namespace fastras
{
    // The sprite fast path (see GSCpuBackend::DrawSprite), same structure as
    // drawTriangleFast: the generic setup and per-pixel arithmetic with
    // PixelWriter/Sampler in place of WritePixel/SampleTexture.
    // lastSampleOnly: only sample the last pixel's texels (through serialCache),
    // writing nothing; used to leave the serial texture cache as the serial
    // draw would (see drawOwnTargetSpriteParallel).
    template <class Palette, class GenericSample>
    __declspec(noinline) void drawSpriteFast(const GSPrimitiveBatch &batch, uint8_t *vram, GSMem::TexturePageCache *serialCache,
                                             Palette &palette, GenericSample &genericSample, bool lastSampleOnly = false)
    {
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;
    u32 z1 = static_cast<u32>(v1.z);

    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);

    const int unclippedX0 = x0;
    const int unclippedY0 = y0;
    const int spanX = std::max(1, x1 - x0);
    const int spanY = std::max(1, y1 - y0);
    const int unclippedX1 = unclippedX0 + spanX - 1;
    const int unclippedY1 = unclippedY0 + spanY - 1;

    // If the sprite rectangle is fully outside scissor, nothing should render.
    if (unclippedX1 < ctx.scissor.x0 || unclippedX0 > ctx.scissor.x1 ||
        unclippedY1 < ctx.scissor.y0 || unclippedY0 > ctx.scissor.y1)
        return;

    const int drawX0 = clampInt(unclippedX0, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY0 = clampInt(unclippedY0, ctx.scissor.y0, ctx.scissor.y1);
    const int drawX1 = clampInt(unclippedX1, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY1 = clampInt(unclippedY1, ctx.scissor.y0, ctx.scissor.y1);

    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;
    const auto &tex = ctx.tex0;
    dispatch(ctx.frame.psm, ctx.zbuf.psm, textureKind(state), [&](auto fb24Tag, auto z24Tag, auto texTag) 
    {
        constexpr bool kFb24 = decltype(fb24Tag)::value;
        constexpr bool kZ24 = decltype(z24Tag)::value;
        constexpr int kTex = decltype(texTag)::value;
        PixelWriter<kFb24, kZ24> writer;
        writer.init(state, vram);

        if constexpr (kTex == 0)
        {
            for (int y = drawY0; y <= drawY1; ++y)
            {
                if (!rowIsMine(y))
                    continue;
                writer.beginRow(y);
                for (int x = drawX0; x <= drawX1; ++x)
                    writer.write(x, writer.zAddr(x), z1, r, g, b, a, v1.fog, false);
            }
        }
        else
        {
            const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);
            const int texW = state.textureWidth;
            const int texH = state.textureHeight;

            float u0f, v0f, u1f, v1f;
            if (state.prim.fst)
            {
                u0f = static_cast<float>(v0.u >> 4);
                v0f = static_cast<float>(v0.v >> 4);
                u1f = static_cast<float>(v1.u >> 4);
                v1f = static_cast<float>(v1.v >> 4);
            }
            else
            {
                const float q0 = fabsQ(v0.q);
                const float q1 = fabsQ(v1.q);
                u0f = (v0.s / q0) * static_cast<float>(texW);
                v0f = (v0.t / q0) * static_cast<float>(texH);
                u1f = (v1.s / q1) * static_cast<float>(texW);
                v1f = (v1.t / q1) * static_cast<float>(texH);
            }

            float spriteW = static_cast<float>(spanX);
            float spriteH = static_cast<float>(spanY);
            if (spriteW < 1.0f)
                spriteW = 1.0f;
            if (spriteH < 1.0f)
                spriteH = 1.0f;

            const int firstY = lastSampleOnly ? drawY1 : drawY0;
            const int firstX = lastSampleOnly ? drawX1 : drawX0;
            for (int y = firstY; y <= drawY1; ++y)
            {
                if (!rowIsMine(y))
                    continue;
                writer.beginRow(y);
                float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;
                float texVf = v0f + (v1f - v0f) * ty;

                for (int x = (y == drawY1 ? firstX : drawX0); x <= drawX1; ++x)
                {
                    float tx = (static_cast<float>(x - unclippedX0) + 0.5f) / spriteW;
                    float texUf = u0f + (u1f - u0f) * tx;
                    uint32_t texel = 0xFFFF00FFu;
                    if (state.prim.fst)
                    {
                        const int fixedU = static_cast<int>((texUf * 16.0f) + 0.5f);
                        const int fixedV = static_cast<int>((texVf * 16.0f) + 0.5f);
                        const uint16_t sampleU = static_cast<uint16_t>(clampInt(fixedU, 0, 0xFFFF));
                        const uint16_t sampleV = static_cast<uint16_t>(clampInt(fixedV, 0, 0xFFFF));
                        if constexpr (kTex == 1)
                            texel = genericSample(0.0f, 0.0f, 1.0f, sampleU, sampleV);
                        else
                            texel = sampler.sample(0.0f, 0.0f, 1.0f, sampleU, sampleV);
                    }
                    else
                    {
                        if constexpr (kTex == 1)
                            texel = genericSample(texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);
                        else
                            texel = sampler.sample(texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);
                    }

                    uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                    uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                    uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                    uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                    if (lastSampleOnly)
                        continue;
                    const TextureCombineResult color = combine(tex, r, g, b, a, tr, tg, tb, ta);
                    writer.write(x, writer.zAddr(x), z1, color.r, color.g, color.b, color.a, v1.fog, false);
                }
            }
        }
    });
    }

    // ---- Serial sprites split across threads -------------------------------
    // Sprites the frontend keeps serial (they sample the buffer they draw into)
    // are drawn by a small pool when the texels they can read lie in pages that
    // the draw does not write (frame and Z pages disjoint from the texture's):
    // then every pixel reads the same texels in any order, and each pixel has
    // one owner thread, so VRAM ends up the same. The serial texture page cache
    // is left as the serial draw leaves it: the draw starts only if the cached
    // page (if any) still matches VRAM, and afterwards the last pixel's texels
    // are looked up through it again (same lookups, same last page).
    // PS2X_GS_OWNPAR=0 turns it off; =N sets the thread count (default: as many
    // as the frontend's PS2X_GS_WORKERS).
    struct OwnPool
    {
        uint32_t n = 1;
        std::mutex busy;
        std::atomic<uint64_t> generation{0};
        std::atomic<uint32_t> remaining{0};
        const GSPrimitiveBatch *batch = nullptr;
        uint8_t *vram = nullptr;
        uint32_t minPixels = 2048;
    };

    inline void ownPoolDraw(OwnPool &pool, uint32_t k)
    {
        t_rowIndex = k;
        t_rowCount = pool.n;
        auto noPalette = [](uint8_t) -> uint32_t { return 0u; };
        auto noGeneric = [](float, float, float, uint16_t, uint16_t) -> uint32_t { return 0u; };
        drawSpriteFast(*pool.batch, pool.vram, nullptr, noPalette, noGeneric);
        t_rowIndex = 0u;
        t_rowCount = 1u;
    }

    inline OwnPool *ownPool()
    {
        static OwnPool *const pool = []() -> OwnPool *
        {
            uint32_t n;
            const char *v = std::getenv("PS2X_GS_OWNPAR");
            if (v && *v)
                n = static_cast<uint32_t>(std::clamp<unsigned long>(std::strtoul(v, nullptr, 0), 0ul, 16ul));
            else if (const char *w = std::getenv("PS2X_GS_WORKERS"); w && *w)
                n = static_cast<uint32_t>(std::clamp<unsigned long>(std::strtoul(w, nullptr, 0), 1ul, 16ul));
            else
                n = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency()) - 2, 1, 4));
            std::fprintf(stderr, "[gs] serial sprite threads: %u\n", n <= 1u ? 1u : n);
            if (n <= 1u || !enabled())
                return nullptr;
            OwnPool *p = new OwnPool; // never freed: detached threads use it
            p->n = n;
            if (const char *m = std::getenv("PS2X_GS_OWNPAR_MIN"); m && *m)
                p->minPixels = static_cast<uint32_t>(std::strtoul(m, nullptr, 0));
            for (uint32_t k = 1; k < n; ++k)
            {
                std::thread([p, k]
                {
                    uint64_t seen = 0;
                    for (;;)
                    {
                        uint64_t gen = p->generation.load(std::memory_order_acquire);
                        for (int spin = 0; gen == seen && spin < 2048; ++spin)
                        {
                            _mm_pause();
                            gen = p->generation.load(std::memory_order_acquire);
                        }
                        while (gen == seen)
                        {
                            p->generation.wait(seen, std::memory_order_acquire);
                            gen = p->generation.load(std::memory_order_acquire);
                        }
                        seen = gen;
                        ownPoolDraw(*p, k);
                        if (p->remaining.fetch_sub(1u, std::memory_order_acq_rel) == 1u)
                            p->remaining.notify_one();
                    }
                }).detach();
            }
            return p;
        }();
        return pool;
    }

    // Pages [lo, hi] (8 KB units) that a 32-bit-layout buffer region can touch.
    struct PageSpan
    {
        uint32_t lo, hi;
        bool overlaps(const PageSpan &o) const { return lo <= o.hi && o.lo <= hi; }
    };
    inline PageSpan pageSpan(uint32_t block, uint32_t bw, int r0, int r1, int c0, int c1)
    {
        return {block / 32u + static_cast<uint32_t>(r0 / 32) * bw + static_cast<uint32_t>(c0 / 64),
                block / 32u + static_cast<uint32_t>(r1 / 32) * bw + static_cast<uint32_t>(c1 / 64)};
    }

    // Range of texel coordinates wrapTextureCoordinate can return.
    inline bool texelRange(uint8_t mode, int size, uint16_t regionMin, uint16_t regionMax, int &lo, int &hi)
    {
        switch (mode & 3u)
        {
        case 0: // REPEAT: c & (size - 1)
        case 1: // CLAMP
            lo = 0;
            hi = size - 1;
            return size > 0;
        case 2: // REGION_CLAMP: min(max(c, rmin), rmax)
            lo = std::min<int>(regionMin, regionMax);
            hi = regionMax;
            return true;
        default:
            return false;
        }
    }

    // Layout of GSMem::TexturePageCache (private members), to check its page.
    struct TexturePageCacheView
    {
        alignas(64) std::array<uint8_t, GSMem::TexturePageCache::kPageSize> bytes;
        uint32_t pageBase;
    };
    static_assert(sizeof(TexturePageCacheView) == sizeof(GSMem::TexturePageCache));

    // Returns false (nothing drawn) when the sprite must be drawn serially.
    inline bool drawSerialSpriteParallel(const GSPrimitiveBatch &batch, uint8_t *vram, GSMem::TexturePageCache &serialCache)
    {
        const GSDrawState &state = batch.state;
        if (textureKind(state) != 3)
            return false;
        OwnPool *const pool = ownPool();
        if (!pool)
            return false;
        const auto &ctx = state.context;
        const GSVertex &v0 = batch.vertices[0];
        const GSVertex &v1 = batch.vertices[1];
        const int ofx = ctx.xyoffset.ofx >> 4;
        const int ofy = ctx.xyoffset.ofy >> 4;
        int x0 = static_cast<int>(v0.x) - ofx, y0 = static_cast<int>(v0.y) - ofy;
        int x1 = static_cast<int>(v1.x) - ofx, y1 = static_cast<int>(v1.y) - ofy;
        if (x0 > x1)
            std::swap(x0, x1);
        if (y0 > y1)
            std::swap(y0, y1);
        const int ux1 = x0 + std::max(1, x1 - x0) - 1;
        const int uy1 = y0 + std::max(1, y1 - y0) - 1;
        if (ux1 < ctx.scissor.x0 || x0 > ctx.scissor.x1 || uy1 < ctx.scissor.y0 || y0 > ctx.scissor.y1)
            return false;
        const int dx0 = clampInt(x0, ctx.scissor.x0, ctx.scissor.x1);
        const int dy0 = clampInt(y0, ctx.scissor.y0, ctx.scissor.y1);
        const int dx1 = clampInt(ux1, ctx.scissor.x0, ctx.scissor.x1);
        const int dy1 = clampInt(uy1, ctx.scissor.y0, ctx.scissor.y1);
        if (dx0 > dx1 || dy0 > dy1 || dx0 < 0 || dy0 < 0)
            return false;
        if (static_cast<uint64_t>(dx1 - dx0 + 1) * static_cast<uint64_t>(dy1 - dy0 + 1) < pool->minPixels)
            return false;

        // Texels the sampler can read.
        const uint64_t clamp = ctx.clamp;
        int tu0, tu1, tv0, tv1;
        if (!texelRange(static_cast<uint8_t>(clamp & 3u), state.textureWidth,
                        static_cast<uint16_t>((clamp >> 4) & 0x3FFu), static_cast<uint16_t>((clamp >> 14) & 0x3FFu), tu0, tu1) ||
            !texelRange(static_cast<uint8_t>((clamp >> 2) & 3u), state.textureHeight,
                        static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), tv0, tv1))
            return false;
        const uint32_t tbp = ctx.tex0.tbp0;
        if ((tbp % 32u) != 0u)
            return false;
        const PageSpan texPages = pageSpan(tbp, ctx.tex0.tbw, tv0, tv1, tu0, tu1);
        const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
        const PageSpan fbPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, dy0, dy1, dx0, dx1);
        constexpr uint32_t kPages = static_cast<uint32_t>(GSMem::MEMORY_SIZE / GSMem::TexturePageCache::kPageSize);
        if (texPages.hi >= kPages || fbPages.hi >= kPages)
            return false;

        // In place (texture pages are frame pages): allowed when the texture is
        // the frame buffer itself and every pixel's sample depends only on its
        // own texel (fst coordinates landing on texel centres or, point
        // sampled, on its own texel; the other bilinear taps then have weight
        // 0). Each pixel reads its texel before writing it and no other pixel
        // writes it, so the serial draw, through its page cache or not, reads
        // only pre-draw values, as the threads do.
        const bool inPlace = texPages.overlaps(fbPages);
        thread_local std::vector<int16_t> colTex, rowTex;
        const bool linear = state.linearFilter;
        if (inPlace)
        {
            if (!state.prim.fst ||
                tbp != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != fbw)
                return false;
            const int spanX = std::max(1, x1 - x0);
            const int spanY = std::max(1, y1 - y0);
            const float spriteW = static_cast<float>(spanX);
            const float spriteH = static_cast<float>(spanY);
            // Texel columns/rows each pixel column/row samples (pairs: tap 0, tap 1).
            auto axis = [&](int p, int unclipped0, float span, float a0, float a1, int size, uint8_t mode,
                            uint16_t rmin, uint16_t rmax, int16_t *out) -> bool
            {
                const float t = (static_cast<float>(p - unclipped0) + 0.5f) / span;
                const float tf = a0 + (a1 - a0) * t;
                const int fixed = static_cast<int>((tf * 16.0f) + 0.5f);
                const uint16_t s16 = static_cast<uint16_t>(clampInt(fixed, 0, 0xFFFF));
                const float texF = static_cast<float>(s16) / 16.0f;
                if (!linear)
                {
                    const int c = wrapTextureCoordinate(static_cast<int>(texF), size, mode, rmin, rmax);
                    out[0] = out[1] = static_cast<int16_t>(c);
                    return c == p;
                }
                const float sm = texF - 0.5f;
                const int i0 = static_cast<int>(std::floor(sm));
                const float f = sm - static_cast<float>(i0);
                const int c0 = wrapTextureCoordinate(i0, size, mode, rmin, rmax);
                const int c1 = wrapTextureCoordinate(i0 + 1, size, mode, rmin, rmax);
                out[0] = static_cast<int16_t>(c0);
                out[1] = static_cast<int16_t>(c1);
                return f == 0.0f && c0 == p;
            };
            colTex.resize(static_cast<size_t>(dx1 + 1) * 2u);
            rowTex.resize(static_cast<size_t>(dy1 + 1) * 2u);
            const float u0f = static_cast<float>(v0.u >> 4), u1f = static_cast<float>(v1.u >> 4);
            const float v0f = static_cast<float>(v0.v >> 4), v1f = static_cast<float>(v1.v >> 4);
            for (int x = dx0; x <= dx1; ++x)
                if (!axis(x, x0, spriteW, u0f, u1f, state.textureWidth, static_cast<uint8_t>(clamp & 3u),
                          static_cast<uint16_t>((clamp >> 4) & 0x3FFu), static_cast<uint16_t>((clamp >> 14) & 0x3FFu), &colTex[x * 2]))
                    return false;
            for (int y = dy0; y <= dy1; ++y)
                if (!axis(y, y0, spriteH, v0f, v1f, state.textureHeight, static_cast<uint8_t>((clamp >> 2) & 3u),
                          static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), &rowTex[y * 2]))
                    return false;
        }
        if ((ctx.test & (1ull << 16)) != 0u)
        {
            const PageSpan zPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, dy0, dy1, dx0, dx1);
            if (zPages.hi >= kPages || texPages.overlaps(zPages))
                return false;
        }

        // The serial cache must hold what VRAM holds (or nothing).
        const auto &view = reinterpret_cast<const TexturePageCacheView &>(serialCache);
        if (view.pageBase != UINT32_MAX &&
            std::memcmp(view.bytes.data(), vram + view.pageBase, GSMem::TexturePageCache::kPageSize) != 0)
            return false;

        // In place: replay the serial draw's texel lookups (addresses only) to
        // find the page its cache ends on and the lookup that loaded it.
        constexpr uint32_t kPageSize = GSMem::TexturePageCache::kPageSize;
        constexpr uint32_t kPageMask = ~(kPageSize - 1u);
        const uint32_t fbBlock = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        uint32_t finalBase = UINT32_MAX;
        int missY = dy0, missX = dx0;
        thread_local std::array<uint8_t, GSMem::TexturePageCache::kPageSize> preDraw;
        if (inPlace)
        {
            const uint32_t tbw = ctx.tex0.tbw;
            auto texAddr = [&](int u, int v) -> uint32_t
            {
                return row32(g_pageC32, tbp, tbw, static_cast<uint32_t>(v)).byteAddr(static_cast<uint32_t>(u));
            };
            // Sampler::sample's point() calls for pixel (x, y), in order.
            auto lookups = [&](int x, int y, uint32_t *out) -> int
            {
                const int cx0 = colTex[x * 2], cx1 = colTex[x * 2 + 1];
                const int ry0 = rowTex[y * 2], ry1 = rowTex[y * 2 + 1];
                int n = 0;
                out[n++] = texAddr(cx0, ry0);
                if (linear)
                {
                    if (cx1 != cx0)
                        out[n++] = texAddr(cx1, ry0);
                    if (ry1 != ry0)
                        out[n++] = texAddr(cx0, ry1);
                    if (cx1 != cx0 && ry1 != ry0)
                        out[n++] = texAddr(cx1, ry1);
                }
                return n;
            };
            uint32_t r[4];
            const int lastN = lookups(dx1, dy1, r);
            finalBase = r[lastN - 1] & kPageMask;
            bool found = false;
            for (int y = dy1; y >= dy0 && !found; --y)
            {
                for (int x = dx1; x >= dx0 && !found; --x)
                {
                    const int n = lookups(x, y, r);
                    for (int i = n - 1; i >= 0; --i)
                    {
                        if ((r[i] & kPageMask) == finalBase)
                            continue;
                        // The next lookup loaded the final page.
                        if (i < n - 1)
                        {
                            missY = y;
                            missX = x;
                        }
                        else if (x < dx1)
                        {
                            missY = y;
                            missX = x + 1;
                        }
                        else
                        {
                            missY = y + 1;
                            missX = dx0;
                        }
                        found = true;
                        break;
                    }
                }
            }
            // Not found: every lookup is on the final page, so the cache held
            // it from before the draw (== VRAM, checked above) or loaded it at
            // the first lookup: missY/missX stay at the first pixel.
            std::memcpy(preDraw.data(), vram + finalBase, kPageSize);
        }

        std::unique_lock<std::mutex> lock(pool->busy, std::try_to_lock);
        if (!lock.owns_lock())
            return false;
        pool->batch = &batch;
        pool->vram = vram;
        pool->remaining.store(pool->n - 1u, std::memory_order_release);
        pool->generation.fetch_add(1u, std::memory_order_acq_rel);
        pool->generation.notify_all();
        ownPoolDraw(*pool, 0u);
        uint32_t left = pool->remaining.load(std::memory_order_acquire);
        for (int spin = 0; left != 0u && spin < 4096; ++spin)
        {
            _mm_pause();
            left = pool->remaining.load(std::memory_order_acquire);
        }
        while (left != 0u)
        {
            pool->remaining.wait(left, std::memory_order_acquire);
            left = pool->remaining.load(std::memory_order_acquire);
        }
        pool->batch = nullptr;

        if (!inPlace)
        {
            // Texture pages were not written: looking up the last pixel's texels
            // through the cache leaves it on the page (and bytes) the serial draw
            // would have left it on.
            auto noPalette = [](uint8_t) -> uint32_t { return 0u; };
            auto noGeneric = [](float, float, float, uint16_t, uint16_t) -> uint32_t { return 0u; };
            drawSpriteFast(batch, vram, &serialCache, noPalette, noGeneric, true);
            return true;
        }
        // In place: the serial cache would end on the page of the last texel
        // lookup, holding that page as it was at the lookup that loaded it (the
        // pre-draw page plus the pixels written before that lookup's pixel).
        // missY/missX: that pixel; finalBase: that page.
        auto &cacheOut = reinterpret_cast<TexturePageCacheView &>(serialCache);
        std::memcpy(cacheOut.bytes.data(), preDraw.data(), kPageSize);
        for (int y = dy0; y <= missY; ++y)
        {
            const int xEnd = y < missY ? dx1 : missX - 1;
            const Row32 row = row32(g_pageC32, fbBlock, fbw, static_cast<uint32_t>(y));
            for (int x = dx0; x <= xEnd; ++x)
            {
                const uint32_t a = row.byteAddr(static_cast<uint32_t>(x));
                if ((a & kPageMask) == finalBase)
                    std::memcpy(cacheOut.bytes.data() + (a & (kPageSize - 1u)), vram + a, 4u);
            }
        }
        cacheOut.pageBase = finalBase;
        return true;
    }
}

