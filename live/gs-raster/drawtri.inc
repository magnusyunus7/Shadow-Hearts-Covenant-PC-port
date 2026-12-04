void GSCpuBackend::DrawTriangle(const GSPrimitiveBatch &batch)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const auto &ctx = state.context;
    static const bool earlyDepth = []
    {
        const char *value = std::getenv("PS2X_GS_EARLY_DEPTH");
        return !value || value[0] != '0';
    }();
    const bool depthTestEnabled = (ctx.test & (1ull << 16)) != 0u;
    const uint32_t ztestMethod = depthTestEnabled ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
    if (earlyDepth && ztestMethod == 0u)
        return;

    // claude-gsraster: fast path for 32-bit-layout frame/Z buffers (see
    // fastras::drawTriangleFast); PS2X_GS_FASTRAST=0 = this function as before.
    if (earlyDepth && m_vram && fastras::formatsSupported(state) && fastras::enabled())
    {
        const auto &tex = ctx.tex0;
        uint32_t *const paletteColors = t_paletteColors.data();
        uint64_t *const paletteValid = t_paletteValid.data();
        auto palette = [this, &state, &tex, paletteColors, paletteValid](uint8_t index) [[msvc::forceinline]] -> uint32_t
        {
            const uint64_t bit = 1ull << (index & 63u);
            uint64_t &valid = paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                paletteColors[index] = LookupCLUT(state, index, tex.cpsm, tex.csm, tex.csa, tex.psm);
                valid |= bit;
            }
            return paletteColors[index];
        };
        auto genericSample = [this, &state](float s, float t, float q, uint16_t u, uint16_t v) -> uint32_t
        {
            return SampleTexture(state, s, t, q, u, v);
        };
        // Parallel runs never sample pages written earlier in the run (the
        // frontend joins first), so their page cache always matches VRAM:
        // read VRAM directly. The serial path keeps its cache.
        fastras::drawTriangleFast(batch, m_vram, t_textureCache ? nullptr : &m_texturePageCache, palette, genericSample, earlyDepth);
        return;
    }
    const u32 zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    const u32 fbw = std::max<u32>(ctx.frame.fbw, 1u);

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    float fx0 = v0.x - static_cast<float>(ofx);
    float fy0 = v0.y - static_cast<float>(ofy);
    float fx1 = v1.x - static_cast<float>(ofx);
    float fy1 = v1.y - static_cast<float>(ofy);
    float fx2 = v2.x - static_cast<float>(ofx);
    float fy2 = v2.y - static_cast<float>(ofy);

    int minX = static_cast<int>(std::floor(std::min({fx0, fx1, fx2})));
    int maxX = static_cast<int>(std::ceil(std::max({fx0, fx1, fx2})));
    int minY = static_cast<int>(std::floor(std::min({fy0, fy1, fy2})));
    int maxY = static_cast<int>(std::ceil(std::max({fy0, fy1, fy2})));

    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);
    maxX = clampInt(maxX, ctx.scissor.x0, ctx.scissor.x1);
    minY = clampInt(minY, ctx.scissor.y0, ctx.scissor.y1);
    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Speed: per row, narrow [minX, maxX] to the pixels whose barycentric
    // weights can pass the edge test. The weights are linear in x, so the span is
    // solved in double precision and then widened by a safety margin (in weight
    // space and in pixels); every pixel inside it still goes through the exact
    // per-pixel test below, so coverage is unchanged. Skips the empty corners of
    // the bounding box, which dominate for thin or diagonal triangles.
    // PS2X_RASTER_SPAN=0 disables it.
    static const bool s_rasterSpan = []
    {
        const char *v = std::getenv("PS2X_RASTER_SPAN");
        return !(v && v[0] == '0');
    }();
    const double spanScale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
    const double dw0dx = static_cast<double>(fy1 - fy2) * spanScale;
    const double dw1dx = static_cast<double>(fy2 - fy0) * spanScale;
    const double dw2dx = -dw0dx - dw1dx;

    for (int y = minY; y <= maxY; ++y)
    {
        if (!rowIsMine(y))
            continue;
        float py = static_cast<float>(y) + 0.5f;
        int rowMinX = minX;
        int rowMaxX = maxX;
        if (s_rasterSpan)
        {
            constexpr double kSpanWeightMargin = 1.0e-2;
            constexpr int kSpanPixelMargin = 2;
            const double pxStart = static_cast<double>(minX) + 0.5;
            const double dpy = static_cast<double>(py) - static_cast<double>(fy2);
            const double w0s = (static_cast<double>(fy1 - fy2) * (pxStart - fx2) + static_cast<double>(fx2 - fx1) * dpy) * spanScale;
            const double w1s = (static_cast<double>(fy2 - fy0) * (pxStart - fx2) + static_cast<double>(fx0 - fx2) * dpy) * spanScale;
            const double w2s = 1.0 - w0s - w1s;
            const double ws[3] = {w0s, w1s, w2s};
            const double dws[3] = {dw0dx, dw1dx, dw2dx};
            double lo = static_cast<double>(minX);
            double hi = static_cast<double>(maxX);
            bool empty = false;
            for (int e = 0; e < 3 && !empty; ++e)
            {
                const double limit = -static_cast<double>(kEdgeEpsilon) - kSpanWeightMargin;
                if (dws[e] == 0.0)
                {
                    if (ws[e] < limit)
                        empty = true;
                    continue;
                }
                // w(x) = ws + dws * (x - minX) >= limit
                const double xCross = static_cast<double>(minX) + (limit - ws[e]) / dws[e];
                if (dws[e] > 0.0)
                    lo = std::max(lo, std::floor(xCross) - kSpanPixelMargin);
                else
                    hi = std::min(hi, std::ceil(xCross) + kSpanPixelMargin);
            }
            if (empty || lo > hi)
                continue;
            rowMinX = static_cast<int>(lo);
            rowMaxX = static_cast<int>(hi);
        }
        for (int x = rowMinX; x <= rowMaxX; ++x)
        {
            float px = static_cast<float>(x) + 0.5f;

            float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
            float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
            float w2 = 1.0f - w0 - w1;

            if (w0 < -kEdgeEpsilon || w1 < -kEdgeEpsilon || w2 < -kEdgeEpsilon)
                continue;

            const uint32_t z = static_cast<uint32_t>(v0.z * w0 + v1.z * w1 + v2.z * w2 + 0.5);
            // Depth failure suppresses every write, including alpha-test fallback
            // writes. Reject covered fragments before texture sampling and blending.
            if (earlyDepth && ztestMethod >= 2u)
            {
                const uint32_t storedZ = ReadVramUnlocked(ctx.zbuf.psm, zbp, fbw, x, y);
                if (z < storedZ || (ztestMethod == 3u && z == storedZ))
                    continue;
            }

            uint8_t r, g, b, a;
            if (state.prim.iip)
            {
                r = clampU8(static_cast<int>(v0.r * w0 + v1.r * w1 + v2.r * w2));
                g = clampU8(static_cast<int>(v0.g * w0 + v1.g * w1 + v2.g * w2));
                b = clampU8(static_cast<int>(v0.b * w0 + v1.b * w1 + v2.b * w2));
                a = clampU8(static_cast<int>(v0.a * w0 + v1.a * w1 + v2.a * w2));
            }
            else
            {
                r = v2.r;
                g = v2.g;
                b = v2.b;
                a = v2.a;
            }

            if (state.prim.tme)
            {
                float is, it, iq;
                uint16_t iu, iv;
                if (state.prim.fst)
                {
                    iu = static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2);
                    iv = static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2);
                    is = 0.0f;
                    it = 0.0f;
                    iq = 1.0f;
                }
                else
                {
                    // The GS DDA interpolates the homogeneous S, T and Q
                    // values. Texel coordinates are calculated from S/Q and
                    // T/Q only after interpolation.
                    is = v0.s * w0 + v1.s * w1 + v2.s * w2;
                    it = v0.t * w0 + v1.t * w1 + v2.t * w2;
                    iq = v0.q * w0 + v1.q * w1 + v2.q * w2;
                    iu = 0;
                    iv = 0;
                }

                uint32_t texel = SampleTexture(state, is, it, iq, iu, iv);

                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const auto &tex = ctx.tex0;
                const uint8_t shadeR = r;
                const uint8_t shadeG = g;
                const uint8_t shadeB = b;
                const uint8_t shadeA = a;
                const TextureCombineResult color = combineTexture(tex, shadeR, shadeG, shadeB, shadeA, tr, tg, tb, ta);

                r = color.r;
                g = color.g;
                b = color.b;
                a = color.a;
            }

            const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
            WritePixel(state, x, y, z, r, g, b, a, fog, earlyDepth);
        }
    }
}

