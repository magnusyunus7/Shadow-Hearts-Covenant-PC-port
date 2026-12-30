        // ---- gsscan: every draw is looked at, nothing is drawn --------------------------------------
        struct ScanKind { uint64_t n = 0, first = 0; std::string example; };
        std::map<std::string, ScanKind> m_scan;
        uint64_t m_scanN = 0, m_scanTex = 0, m_scanPath[6]{}, m_scanOwn[6]{}, m_scanMiss = 0, m_scanFlushless[2]{};
        bool m_scanDirtyCache = false; // a textured draw since the last TEXFLUSH or palette load that was not drawn by the one thread
        std::vector<int32_t> m_scanF = std::vector<int32_t>(16384, -1), m_scanZ = std::vector<int32_t>(16384, -1); // block -> band that writes it
        std::vector<uint32_t> m_scanFUsed, m_scanZUsed;
        static uint32_t scanBlock(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y)
        {
            static const uint8_t t32[4][8] = {{0,1,4,5,16,17,20,21},{2,3,6,7,18,19,22,23},{8,9,12,13,24,25,28,29},{10,11,14,15,26,27,30,31}};
            static const uint8_t t16[8][4] = {{0,2,8,10},{1,3,9,11},{4,6,12,14},{5,7,13,15},{16,18,24,26},{17,19,25,27},{20,22,28,30},{21,23,29,31}};
            static const uint8_t t16s[8][4] = {{0,2,16,18},{1,3,17,19},{8,10,24,26},{9,11,25,27},{4,6,20,22},{5,7,21,23},{12,14,28,30},{13,15,29,31}};
            bw = std::max(bw, 1u);
            uint32_t page = 0, b = 0;
            switch (psm)
            {
            case GS_PSM_T8: page = (y / 64u) * std::max(bw / 2u, 1u) + x / 128u; b = t32[(y / 16u) & 3u][(x / 16u) & 7u]; break;
            case GS_PSM_T4: page = (y / 128u) * std::max(bw / 2u, 1u) + x / 128u; b = t16[(y / 16u) & 7u][(x / 32u) & 3u]; break;
            case GS_PSM_CT16: case GS_PSM_Z16: page = (y / 64u) * bw + x / 64u; b = t16[(y / 8u) & 7u][(x / 16u) & 3u]; break;
            case GS_PSM_CT16S: case GS_PSM_Z16S: page = (y / 64u) * bw + x / 64u; b = t16s[(y / 8u) & 7u][(x / 16u) & 3u]; break;
            default: page = (y / 32u) * bw + x / 64u; b = t32[(y / 8u) & 3u][(x / 8u) & 7u]; break;
            }
            if (psm == GS_PSM_Z32 || psm == GS_PSM_Z24 || psm == GS_PSM_Z16 || psm == GS_PSM_Z16S)
                b ^= 24u;
            return (bp + page * 32u + b) & 16383u;
        }
        struct ScanBand { int band, x0, x1; float u0, u1, v0, v1; bool any; };
        // One axis: texels lo..hi before wrapping -> the ones read; wraps = some lie outside the texture.
        static void scanWrap(int lo, int hi, int size, uint32_t mode, int mn, int mx, std::vector<uint8_t> &used, bool &wraps)
        {
            wraps |= lo < 0 || hi >= size;
            if (hi - lo > 4096) hi = lo + 4096;
            for (int i = lo; i <= hi; ++i)
            {
                const int t = mode == 0u ? i & (size - 1) : mode == 1u ? std::clamp(i, 0, size - 1) : mode == 2u ? std::min(std::max(i, mn), mx) : (i & mn) | mx;
                used[static_cast<size_t>(t) & 2047u] = 1u;
            }
        }
        static const char *scanPsm(uint32_t p)
        {
            switch (p) { case 0: return "CT32"; case 1: return "CT24"; case 2: return "CT16"; case 10: return "CT16S"; case 19: return "T8"; case 20: return "T4"; case 27: return "T8H"; case 36: return "T4HL"; case 44: return "T4HH"; case 48: return "Z32"; case 49: return "Z24"; case 50: return "Z16"; case 58: return "Z16S"; }
            return "?";
        }
        void scanDraw(const GSPrimitiveBatch &b)
        {
            const uint64_t number = m_scanN++;
            const auto &st = b.state;
            const auto &ctx = st.context;
            const auto &tex = ctx.tex0;
            const bool sprite = st.prim.type == GS_PRIM_SPRITE, tme = st.prim.tme;
            m_scanTex += tme;
            // What the front end does with it: the same questions in the same order as in workerLoopAsync.
            static const char *const kPath[6] = {"left out", "chip", "helpers (texels miss the pages written)", "helpers (own pixel only)", "ONE THREAD", "helpers (check sees nothing)"};
            const bool own = ownTargetOf(b);
            Footprint shard;
            int path = sprite && ps2x_gsSpriteDoesNothing(b) ? 0 : prepareGpuSprite(b) ? 1 : !own ? 5 : shardFootprint(b, shard) ? 2 : ownPixelsOnly(b) ? 3 : 4;
            const int elsePath = !own ? 5 : shardFootprint(b, shard) ? 2 : ownPixelsOnly(b) ? 3 : 4; // a sprite for the chip, when the helpers draw it (ROW_SPRITE=1)
            ++m_scanPath[path];
            const auto nothing = [&](const char *why) { if (own) { ScanKind &k = m_scan[std::string(kPath[path]) + " | " + why]; ++k.n; } };
            m_scanOwn[path] += own;
            if (path == 4) ++m_scanFlushless[m_scanDirtyCache ? 1 : 0];
            const bool cacheWasDirty = m_scanDirtyCache;
            if (tme && path != 4) m_scanDirtyCache = true;

            // On its own: which band writes and reads what.
            const uint32_t atst = static_cast<uint32_t>((ctx.test >> 1) & 7u), afail = static_cast<uint32_t>((ctx.test >> 12) & 3u);
            const bool zte = ((ctx.test >> 16) & 1u) != 0u, never = (ctx.test & 1u) != 0u && atst == 0u;
            const uint32_t ztst = static_cast<uint32_t>((ctx.test >> 17) & 3u);
            const bool writesZ = zte && !ctx.zbuf.zmask && !(never && afail != 2u) && ztst != 0u, usesZ = writesZ || (zte && ztst >= 2u);
            const bool writesF = !(never && (afail == 0u || afail == 2u)) && !(zte && ztst == 0u);
            const int ofx = ctx.xyoffset.ofx >> 4, ofy = ctx.xyoffset.ofy >> 4, shift = asyncBandShift();
            const int sx0 = ctx.scissor.x0, sx1 = std::min<int>(ctx.scissor.x1, 2047), sy0 = ctx.scissor.y0, sy1 = std::min<int>(ctx.scissor.y1, 2047);
            const uint32_t n = std::min<uint32_t>(b.vertexCount, 3u);
            float X[3], Y[3], S[3], T[3], Q[3];
            for (uint32_t i = 0; i < n; ++i)
            {
                const GSVertex &v = b.vertices[i];
                X[i] = v.x - ofx; Y[i] = v.y - ofy;
                if (st.prim.fst) { S[i] = v.u / 16.0f; T[i] = v.v / 16.0f; Q[i] = 1.0f; }
                else { S[i] = v.s * st.textureWidth; T[i] = v.t * st.textureHeight; Q[i] = v.q; }
            }
            bool oddUv = false;
            static std::vector<ScanBand> bands;
            bands.clear();
            if (sprite && n >= 2u)
            {
                int x0 = static_cast<int>(b.vertices[0].x) - ofx, y0 = static_cast<int>(b.vertices[0].y) - ofy, x1 = static_cast<int>(b.vertices[1].x) - ofx, y1 = static_cast<int>(b.vertices[1].y) - ofy;
                if (x0 > x1) std::swap(x0, x1);
                if (y0 > y1) std::swap(y0, y1);
                const int w = std::max(1, x1 - x0), h = std::max(1, y1 - y0), dx0 = std::max(x0, sx0), dx1 = std::min(x0 + w - 1, sx1), dy0 = std::max(y0, sy0), dy1 = std::min(y0 + h - 1, sy1);
                if (dx0 > dx1 || dy0 > dy1) return nothing("outside the scissor");
                const float q0 = Q[0] == 0.0f ? 1.0f : std::fabs(Q[0]), q1 = Q[1] == 0.0f ? 1.0f : std::fabs(Q[1]);
                float ua = S[0] / q0, ub = S[1] / q1, va = T[0] / q0, vb = T[1] / q1;
                if (st.prim.fst) { ua = std::floor(ua); ub = std::floor(ub); va = std::floor(va); vb = std::floor(vb); } // as the drawing code takes them
                const auto at = [](float a, float c, int p, int from, int span) { return a + (c - a) * ((static_cast<float>(p - from) + 0.5f) / static_cast<float>(span)); };
                for (int k = dy0 >> shift; k <= dy1 >> shift; ++k)
                {
                    const int ya = std::max(dy0, k << shift), yb = std::min(dy1, ((k + 1) << shift) - 1);
                    float a = at(ua, ub, dx0, x0, w), c = at(ua, ub, dx1, x0, w), d = at(va, vb, ya, y0, h), e = at(va, vb, yb, y0, h);
                    bands.push_back({k, dx0, dx1, std::min(a, c), std::max(a, c), std::min(d, e), std::max(d, e), true});
                }
            }
            else if (n > 0u)
            {
                float ylo = Y[0], yhi = Y[0];
                for (uint32_t i = 1; i < n; ++i) { ylo = std::min(ylo, Y[i]); yhi = std::max(yhi, Y[i]); }
                if (!(std::fabs(ylo) < 1e5f && std::fabs(yhi) < 1e5f)) return;
                const int dy0 = std::max(static_cast<int>(std::floor(ylo)), sy0), dy1 = std::min(static_cast<int>(std::ceil(yhi)), sy1);
                for (int k = dy0 >> shift; dy0 <= dy1 && k <= dy1 >> shift; ++k)
                {
                    // the part of the triangle or line between the band's edges (half a pixel more on each side)
                    const float ya = static_cast<float>(std::max(dy0, k << shift)) - 0.5f, yb = static_cast<float>(std::min(dy1, ((k + 1) << shift) - 1)) + 0.5f;
                    ScanBand r{k, INT_MAX, INT_MIN, 1e9f, -1e9f, 1e9f, -1e9f, false};
                    const auto take = [&](uint32_t i, uint32_t j, float t)
                    {
                        const float x = X[i] + (X[j] - X[i]) * t, q = Q[i] + (Q[j] - Q[i]) * t;
                        r.any = true;
                        r.x0 = std::min(r.x0, static_cast<int>(std::floor(std::clamp(x, -1e5f, 1e5f)))); r.x1 = std::max(r.x1, static_cast<int>(std::ceil(std::clamp(x, -1e5f, 1e5f))));
                        if (!tme) return;
                        const float u = (S[i] + (S[j] - S[i]) * t) / q, v = (T[i] + (T[j] - T[i]) * t) / q;
                        if (!(q > 0.0f) || !(std::fabs(u) < 1e6f) || !(std::fabs(v) < 1e6f)) { oddUv = true; return; }
                        r.u0 = std::min(r.u0, u); r.u1 = std::max(r.u1, u); r.v0 = std::min(r.v0, v); r.v1 = std::max(r.v1, v);
                    };
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        if (Y[i] >= ya && Y[i] <= yb) take(i, i, 0.0f);
                        const uint32_t j = (i + 1u) % n;
                        for (const float e : {ya, yb})
                            if ((Y[i] < e) != (Y[j] < e)) take(i, j, std::clamp((e - Y[i]) / (Y[j] - Y[i]), 0.0f, 1.0f));
                    }
                    r.x0 = std::max(r.x0, sx0); r.x1 = std::min(r.x1, sx1);
                    if (r.any && r.x0 <= r.x1) bands.push_back(r);
                }
            }
            if (bands.empty()) return nothing("outside the scissor");
            if (!writesF && !writesZ) return nothing("writes no pixel (tests)");

            const uint32_t fbp = ctx.frame.fbp * 32u, zbp = ctx.zbuf.zbp * 32u, bw = std::max<uint32_t>(ctx.frame.fbw, 1u), zpsm = ctx.zbuf.psm;
            const bool highTex = tex.psm == GS_PSM_T8H || tex.psm == GS_PSM_T4HL || tex.psm == GS_PSM_T4HH, lowTex = tex.psm == GS_PSM_CT24 || tex.psm == GS_PSM_Z24;
            const uint32_t full = ctx.frame.psm == GS_PSM_CT24 ? 0xFFFFFFu : 0xFFFFFFFFu;
            const bool frameHidden = !writesF || (ctx.frame.fbmsk & full) == full || (highTex && ctx.frame.psm == GS_PSM_CT24) || (highTex && (ctx.frame.fbmsk >> 24) == 0xFFu) || (lowTex && ctx.frame.psm == GS_PSM_CT32 && (ctx.frame.fbmsk & 0xFFFFFFu) == 0xFFFFFFu);
            const bool depthHidden = !writesZ || (highTex && zpsm == GS_PSM_Z24);
            const bool fMarks = writesF && (ctx.frame.fbmsk & full) != full;
            // Far apart, as nearly always? Pages first to last, no wrap at the end of memory.
            int xa = INT_MAX, xb = 0;
            for (const ScanBand &k : bands) { xa = std::min(xa, k.x0); xb = std::max(xb, k.x1); }
            const int yb = std::min(((bands.back().band + 1) << shift) - 1, sy1);
            const auto pages = [&](uint32_t psm, uint32_t base) { uint32_t pw, ph; pageSize(psm, pw, ph); const uint32_t f = base / 32u; return std::pair<uint32_t, uint32_t>(f, f + (static_cast<uint32_t>(yb) / ph) * bw + static_cast<uint32_t>(xb) / pw); };
            const auto [f0, f1] = pages(ctx.frame.psm, fbp);
            const auto [z0, z1] = pages(zpsm, zbp);
            const bool fzNear = usesZ && (f1 >= 512u || z1 >= 512u || !(f1 < z0 || z1 < f0));
            bool texNear = false;
            if (tme)
            {
                uint32_t first = 0, count = 0; bool high = false;
                textureRange(b, first, count, high);
                texNear = first + count >= 512u || !(first + count < f0 || f1 < first) || (writesZ && !(first + count < z0 || z1 < first)) || f1 >= 512u || z1 >= 512u;
            }
            if (!fzNear && !texNear && !own) return;

            for (uint32_t i : m_scanFUsed) m_scanF[i] = -1;
            for (uint32_t i : m_scanZUsed) m_scanZ[i] = -1;
            m_scanFUsed.clear(); m_scanZUsed.clear();
            bool depthSame = false, depthOther = false;
            for (const ScanBand &k : bands)
                for (int y = std::max(k.band << shift, sy0) & ~7; y <= std::min(((k.band + 1) << shift) - 1, sy1); y += 8)
                    for (int x = k.x0 & ~7; x <= k.x1; x += 8)
                    {
                        if (fMarks) { const uint32_t i = scanBlock(ctx.frame.psm, fbp, bw, x, y); if (m_scanF[i] < 0) m_scanFUsed.push_back(i); m_scanF[i] = m_scanF[i] >= 0 && m_scanF[i] != k.band ? 9999 : k.band; }
                        if (writesZ) { const uint32_t i = scanBlock(zpsm, zbp, bw, x, y); if (m_scanZ[i] < 0) m_scanZUsed.push_back(i); m_scanZ[i] = m_scanZ[i] >= 0 && m_scanZ[i] != k.band ? 9999 : k.band; }
                    }
            if (usesZ && fMarks)
                for (const ScanBand &k : bands)
                    for (int y = std::max(k.band << shift, sy0) & ~7; y <= std::min(((k.band + 1) << shift) - 1, sy1); y += 8)
                        for (int x = k.x0 & ~7; x <= k.x1; x += 8)
                        {
                            const int32_t w = m_scanF[scanBlock(zpsm, zbp, bw, x, y)];
                            if (w >= 0) (w == k.band ? depthSame : depthOther) = true;
                        }
            bool texSame[2]{}, texOther[2]{}, wraps = false; // [0] the frame buffer, [1] the depth buffer
            if (tme && !(frameHidden && depthHidden))
            {
                const uint64_t c = ctx.clamp;
                static std::vector<uint8_t> us(2048), vs(2048);
                const int more = st.linearFilter ? 1 : 0;
                uint32_t cellW = 8u, cellH = 8u;
                if (tex.psm == GS_PSM_T8) cellW = cellH = 16u;
                else if (tex.psm == GS_PSM_T4) { cellW = 32u; cellH = 16u; }
                else if (tex.psm == GS_PSM_CT16 || tex.psm == GS_PSM_CT16S || tex.psm == GS_PSM_Z16 || tex.psm == GS_PSM_Z16S) cellW = 16u;
                for (const ScanBand &k : bands)
                {
                    std::fill(us.begin(), us.end(), uint8_t{0}); std::fill(vs.begin(), vs.end(), uint8_t{0});
                    const float half = more ? 0.5f : 0.0f;
                    const int slack = sprite ? 0 : 1;
                    const int tw = std::max<int>(st.textureWidth, 1), th = std::max<int>(st.textureHeight, 1);
                    if (oddUv || k.u0 > k.u1) { std::fill_n(us.begin(), tw, uint8_t{1}); std::fill_n(vs.begin(), th, uint8_t{1}); }
                    else
                    {
                        // a second texel of weight 0 does not count (sixteenths, as the drawing code has them)
                        const auto lo = [&](float t) { return static_cast<int>(std::floor(std::floor((t - half) * 16.0f + 0.5f) / 16.0f)) - slack; };
                        const auto hi = [&](float t) { const float s = std::floor((t - half) * 16.0f + 0.5f) / 16.0f; return static_cast<int>(more ? std::ceil(s) : std::floor(s)) + slack; };
                        bool wu = false, wv = false;
                        scanWrap(lo(k.u0), hi(k.u1), tw, static_cast<uint32_t>(c & 3u), static_cast<int>((c >> 4) & 1023u), static_cast<int>((c >> 14) & 1023u), us, wu);
                        scanWrap(lo(k.v0), hi(k.v1), th, static_cast<uint32_t>((c >> 2) & 3u), static_cast<int>((c >> 24) & 1023u), static_cast<int>((c >> 34) & 1023u), vs, wv);
                        if (!sprite) { wu = k.u0 < -1.0f || k.u1 > tw + 1.0f; wv = k.v0 < -1.0f || k.v1 > th + 1.0f; }
                        wraps |= wu || wv;
                    }
                    for (uint32_t v = 0; v < 2048u; v += cellH)
                    {
                        if (std::find(vs.begin() + v, vs.begin() + v + cellH, uint8_t{1}) == vs.begin() + v + cellH) continue;
                        for (uint32_t u = 0; u < 2048u; u += cellW)
                        {
                            if (std::find(us.begin() + u, us.begin() + u + cellW, uint8_t{1}) == us.begin() + u + cellW) continue;
                            const uint32_t i = scanBlock(tex.psm, tex.tbp0, tex.tbw, u, v);
                            if (!frameHidden && m_scanF[i] >= 0) (m_scanF[i] == k.band ? texSame : texOther)[0] = true;
                            if (!depthHidden && m_scanZ[i] >= 0) (m_scanZ[i] == k.band ? texSame : texOther)[1] = true;
                        }
                    }
                }
            }
            const bool other = texOther[0] || texOther[1], same = texSame[0] || texSame[1];
            if (!own && !other && !same && !depthOther && !depthSame) return;
            const bool severalThreads = path == 2 || path == 3 || path == 5 || (path == 1 && elsePath != 4);
            const bool miss = severalThreads && (other || depthOther) && bands.size() > 1u;
            m_scanMiss += miss;
            char head[400], ex[400];
            std::snprintf(head, sizeof(head), "%s%-40s | %-34s | depth over frame: %-11s | %-7s | %-8s fbp=%u fbw=%u %s zbp=%u %s%s | tex=%s",
                          miss ? "MISS " : "", kPath[path],
                          !tme ? "no texture" : other ? (texOther[0] ? (texOther[1] ? "reads other strips of both" : "reads other strips") : "reads other strips of depth") : same ? "reads its own strip only" : "declared pages only, no texel",
                          depthOther ? "OTHER STRIPS" : depthSame ? "same strip" : "no", wraps ? "WRAPS" : "", sprite ? "sprite" : n == 3u ? "triangle" : "line",
                          ctx.frame.fbp, ctx.frame.fbw, scanPsm(ctx.frame.psm), ctx.zbuf.zbp, scanPsm(ctx.zbuf.psm), writesZ ? " written" : usesZ ? " read" : " unused", tme ? "" : "none");
            std::string key = head;
            if (tme) { std::snprintf(head, sizeof(head), "tbp=%u(page %u) tbw=%u %s %dx%d wrap=%u,%u %s", tex.tbp0, tex.tbp0 >> 5, unsigned(tex.tbw), scanPsm(tex.psm), 1 << std::min<int>(tex.tw, 10), 1 << std::min<int>(tex.th, 10), unsigned(ctx.clamp & 3u), unsigned((ctx.clamp >> 2) & 3u), st.linearFilter ? "linear" : "point"); key += head; }
            if (path == 1) key += std::string(" | in ROW_SPRITE=1: ") + kPath[elsePath];
            if (path == 4) key += cacheWasDirty ? " | no TEXFLUSH since another texture" : " | after TEXFLUSH";
            ScanKind &k = m_scan[key];
            if (k.n++ == 0u)
            {
                std::snprintf(ex, sizeof(ex), "draw %llu: scissor %d-%d,%d-%d;", (unsigned long long)number, ctx.scissor.x0, ctx.scissor.x1, ctx.scissor.y0, ctx.scissor.y1);
                k.example = ex;
                for (uint32_t i = 0; i < n; ++i) { std::snprintf(ex, sizeof(ex), " (%.1f,%.1f uv %.2f,%.2f)", X[i], Y[i], S[i] / Q[i], T[i] / Q[i]); k.example += ex; }
            }
        }
    public:
        void scanReport(const char *name)
        {
            drain();
            std::printf("### %s: %llu draws, %llu with a texture. ownTargetOf says yes: %llu. Order matters but several threads draw it: %llu\n", name, (unsigned long long)m_scanN, (unsigned long long)m_scanTex,
                        (unsigned long long)(m_scanOwn[0] + m_scanOwn[1] + m_scanOwn[2] + m_scanOwn[3] + m_scanOwn[4]), (unsigned long long)m_scanMiss);
            std::printf("    left out %llu, chip %llu (of them ownTargetOf %llu), helpers: texels miss %llu, own pixel %llu, plain %llu; one thread %llu (after TEXFLUSH %llu, without %llu)\n", (unsigned long long)m_scanPath[0], (unsigned long long)m_scanPath[1],
                        (unsigned long long)m_scanOwn[1], (unsigned long long)m_scanPath[2], (unsigned long long)m_scanPath[3], (unsigned long long)m_scanPath[5], (unsigned long long)m_scanPath[4], (unsigned long long)m_scanFlushless[0], (unsigned long long)m_scanFlushless[1]);
            std::vector<std::pair<std::string, ScanKind>> v(m_scan.begin(), m_scan.end());
            std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.n > b.second.n; });
            for (const auto &[key, k] : v) std::printf("%8llu  %s\n          %s\n", (unsigned long long)k.n, key.c_str(), k.example.c_str());
            std::fflush(stdout);
            m_scan.clear(); m_scanN = m_scanTex = m_scanMiss = 0; m_scanDirtyCache = false;
            for (auto *a : {m_scanPath, m_scanOwn}) std::fill_n(a, 6, uint64_t{0});
            m_scanFlushless[0] = m_scanFlushless[1] = 0;
        }
    private:
