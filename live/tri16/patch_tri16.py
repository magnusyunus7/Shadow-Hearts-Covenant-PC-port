# patch_tri16.py: 8-wide triangles with CT16 textures (the battle-entry glass shards use a 16-bit copy of the screen).
import sys
p='GS_CPU_BACKEND.cpp'; s=open(p,encoding='utf-8',newline='').read()
crlf='\r\n' in s; s=s.replace('\r\n','\n')
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a[:90]); s=s.replace(a,b)
# switch + tables + check
rep('''    inline bool simdTablesMatch()
    {''','''    // claude-tri16: CT16 texture layout (64x64 pages, 16x8 blocks), same idea:
    //   index = page*4096 + b*128 + kSwz16CY[y&7] + kSwz16BY[(y>>3)&7] + kSwz16CX[x&7] + ((x>>3)&1) + kSwz16BX[(x>>4)&3]
    // Checked against GSMem's own address function once. PS2X_GS_TRI16=0 turns the path off.
    alignas(32) constexpr int32_t kSwz16CX[8] = {0, 2, 8, 10, 16, 18, 24, 26};
    alignas(32) constexpr int32_t kSwz16BX[8] = {0, 256, 1024, 1280, 0, 256, 1024, 1280};
    alignas(32) constexpr int32_t kSwz16CY[8] = {0, 4, 32, 36, 64, 68, 96, 100};
    alignas(32) constexpr int32_t kSwz16BY[8] = {0, 128, 512, 640, 2048, 2176, 2560, 2688};

    inline bool tri16()
    {
        static const bool s_ok = []
        {
            const char *v = std::getenv("PS2X_GS_TRI16");
            if (v && v[0] == '0')
            {
                std::fprintf(stderr, "[gs-tri16] 8-wide 16-bit-texture triangles off (PS2X_GS_TRI16=0)\\n");
                return false;
            }
            // One halfword set at the address this layout gives must be the one ReadCT16 returns.
            std::vector<uint8_t> mem(GSMem::MEMORY_SIZE, 0u);
            bool ok = true;
            for (uint32_t b = 0; ok && b < 32u; ++b)
                for (uint32_t y = 0; ok && y < 64u; ++y)
                    for (uint32_t x = 0; x < 64u; ++x)
                    {
                        const uint32_t i = b * 128u + static_cast<uint32_t>(kSwz16CY[y & 7u] + kSwz16BY[(y >> 3) & 7u] + kSwz16CX[x & 7u] + kSwz16BX[(x >> 4) & 3u]) + ((x >> 3) & 1u);
                        mem[i * 2u] = 0x5Au;
                        mem[i * 2u + 1u] = 0xC3u;
                        ok = GSMem::ReadCT16(mem.data(), b, 1u, x, y) == 0xC35Au;
                        mem[i * 2u] = mem[i * 2u + 1u] = 0u;
                        if (!ok)
                            break;
                    }
            std::fprintf(stderr, "[gs-tri16] 8-wide 16-bit-texture triangles %s\\n", ok ? "on" : "off (layout check failed)");
            return ok;
        }();
        return s_ok;
    }

    inline bool simdTablesMatch()
    {''')
# texture range: the part of the texture this triangle can reach (the game declares 1024x1024)
rep('''            uint64_t tLo = 0, tHi = 0;
            const uint32_t uMax = wrapU >= 2u ? 1023u : static_cast<uint32_t>(texW - 1);
            const uint32_t vMax = wrapV >= 2u ? 1023u : static_cast<uint32_t>(texH - 1);
            if (texW <= 0 || texH <= 0 || !bufferRange(tbp, tbw, uMax, 0u, vMax, tLo, tHi))
            {''','''            uint64_t tLo = 0, tHi = 0;
            uint32_t uMax = wrapU >= 2u ? 1023u : static_cast<uint32_t>(texW - 1);
            uint32_t vMax = wrapV >= 2u ? 1023u : static_cast<uint32_t>(texH - 1);
            bool rangeOk = texW > 0 && texH > 0;
            if constexpr (kTex == 7)
            {
                uint32_t vMin = 0u;
                float us[3], vs[3];
                bool bounded = wrapU < 2u && wrapV < 2u;
                const GSVertex *const vv[3] = {&v0, &v1, &v2};
                for (int i = 0; i < 3; ++i)
                {
                    if (fst)
                    {
                        us[i] = static_cast<float>(vv[i]->u) / 16.0f;
                        vs[i] = static_cast<float>(vv[i]->v) / 16.0f;
                    }
                    else
                    {
                        bounded = bounded && vv[i]->q > 1.0e-6f;
                        us[i] = vv[i]->s / vv[i]->q * static_cast<float>(texW);
                        vs[i] = vv[i]->t / vv[i]->q * static_cast<float>(texH);
                    }
                }
                if (bounded)
                {
                    // Inside a triangle with q > 0 the coordinates stay between the corners'.
                    const float uLo = std::min({us[0], us[1], us[2]}) - 3.0f, uHi = std::max({us[0], us[1], us[2]}) + 3.0f;
                    const float vLo = std::min({vs[0], vs[1], vs[2]}) - 3.0f, vHi = std::max({vs[0], vs[1], vs[2]}) + 3.0f;
                    if (wrapU == 1u || (uLo >= 0.0f && uHi < static_cast<float>(texW)))
                        uMax = static_cast<uint32_t>(std::clamp(uHi, 0.0f, static_cast<float>(texW - 1)));
                    if (wrapV == 1u || (vLo >= 0.0f && vHi < static_cast<float>(texH)))
                    {
                        vMin = static_cast<uint32_t>(std::clamp(vLo, 0.0f, static_cast<float>(texH - 1)));
                        vMax = static_cast<uint32_t>(std::clamp(vHi, 0.0f, static_cast<float>(texH - 1)));
                    }
                }
                // bufferRange with 64-row pages.
                rangeOk = rangeOk && bufferRange(tbp, tbw, uMax, vMin >> 1, vMax >> 1, tLo, tHi);
            }
            else
                rangeOk = rangeOk && bufferRange(tbp, tbw, uMax, 0u, vMax, tLo, tHi);
            if (!rangeOk)
            {''')
rep('''        auto texRow = [&](__m256i v) [[msvc::forceinline]]
        {
''','''        auto texRow = [&](__m256i v) [[msvc::forceinline]]
        {
            if constexpr (kTex == 7)
            {
                const __m256i page16 = _mm256_add_epi32(tbpPage, _mm256_mullo_epi32(_mm256_srli_epi32(v, 6), vtbw));
                return _mm256_add_epi32(_mm256_add_epi32(_mm256_slli_epi32(page16, 12), _mm256_slli_epi32(texRowConst, 1)),
                                        _mm256_add_epi32(swz(_mm256_load_si256(reinterpret_cast<const __m256i *>(kSwz16CY)), v),
                                                         swz(_mm256_load_si256(reinterpret_cast<const __m256i *>(kSwz16BY)), _mm256_srli_epi32(v, 3))));
            }
''')
rep('''        auto texCol = [&](__m256i u) [[msvc::forceinline]]
        {
''','''        auto texCol = [&](__m256i u) [[msvc::forceinline]]
        {
            if constexpr (kTex == 7)
                return _mm256_add_epi32(_mm256_add_epi32(_mm256_slli_epi32(_mm256_srli_epi32(u, 6), 12), _mm256_and_si256(_mm256_srli_epi32(u, 3), ione)),
                                        _mm256_add_epi32(swz(_mm256_load_si256(reinterpret_cast<const __m256i *>(kSwz16CX)), u),
                                                         swz(_mm256_load_si256(reinterpret_cast<const __m256i *>(kSwz16BX)), _mm256_srli_epi32(u, 4))));
''')
rep('''        auto fetch = [&](__m256i rowPart, __m256i colPart) [[msvc::forceinline]]
        {
''','''        auto fetch = [&](__m256i rowPart, __m256i colPart) [[msvc::forceinline]]
        {
            if constexpr (kTex == 7)
            {
                // ReadCT16, Rgba5551ToRgba8888, applyTexa.
                const __m256i idx = _mm256_add_epi32(rowPart, colPart);
                const __m256i word = _mm256_i32gather_epi32(reinterpret_cast<const int *>(vram), _mm256_and_si256(_mm256_slli_epi32(idx, 1), memMask), 1);
                const __m256i c = _mm256_srlv_epi32(word, _mm256_slli_epi32(_mm256_and_si256(idx, ione), 4));
                const __m256i rgb = _mm256_or_si256(_mm256_and_si256(_mm256_slli_epi32(c, 3), _mm256_set1_epi32(0xF8)),
                                                    _mm256_or_si256(_mm256_and_si256(_mm256_slli_epi32(c, 6), _mm256_set1_epi32(0xF800)),
                                                                    _mm256_and_si256(_mm256_slli_epi32(c, 9), _mm256_set1_epi32(0xF80000))));
                __m256i low = ta0Hi;
                if (aem)
                    low = _mm256_andnot_si256(_mm256_cmpeq_epi32(rgb, izero), low);
                const __m256i high = _mm256_srai_epi32(_mm256_slli_epi32(c, 16), 31); // all ones where bit 15 is set
                return _mm256_or_si256(rgb, _mm256_blendv_epi8(low, ta1Hi, high));
            }
''')
rep('''        const __m256i ta0Hi = _mm256_set1_epi32(static_cast<int>(ta0 << 24));
''','''        const __m256i ta0Hi = _mm256_set1_epi32(static_cast<int>(ta0 << 24));
        const __m256i ta1Hi = _mm256_set1_epi32(static_cast<int>(static_cast<uint32_t>(state.texa.ta1) << 24)); // claude-tri16
''')
rep('''            if constexpr (kTex == 1)
                simdCount(kSimdGeneric);
''','''            if constexpr (kTex == 1)
            {
                if (serialCache == nullptr && tex.psm == GS_PSM_CT16 && tri16()) // claude-tri16
                {
                    const TriSetup su{minX, maxX, minY, maxY, fx0, fy0, fx1, fy1, fx2, fy2, winding, invAbsDenom, std::fabs(denom),
                                      spanScale, dw0dx, dw1dx, dw2dx, s_rasterSpan, ztestMethod};
                    if (drawTriangleSimd<kFb24, kZ24, 7>(su, state, v0, v1, v2, vram, palette))
                        return;
                }
                else
                    simdCount(kSimdGeneric);
            }
''')
open(p,'w',encoding='utf-8',newline='').write(s.replace('\n','\r\n') if crlf else s)
print('patched')
