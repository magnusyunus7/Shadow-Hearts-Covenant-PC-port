"""GS_CPU_BACKEND_texf.cpp from claude-tlsfit/GS_CPU_BACKEND.cpp: bilinear T8H texels of 8-wide triangles through a palette of floats
(four texels per pixel, one register per texel) instead of eight gathers and sixteen conversions. PS2X_GS_TEXF=0 = as before."""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h.parent/'claude-tlsfit'/'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""        bool full = false; // all 256 decoded
""","""        bool full = false; // all 256 decoded
        const float *flt = nullptr; // claude-texf: the 256 colours as floats, made on first use
""")
sub("""    bool palCacheOn()
""","""    inline uint32_t palSlot() // claude-texf: of the entry in use
    {
        for (uint32_t i = 0; i < 8u; ++i)
            if (t_pal == &t_palCache[i])
                return i;
        return 8u;
    }
    bool palCacheOn()
""")
sub("""            t_pal->valid = {};
            t_pal->full = false;
            return;
""","""            t_pal->valid = {};
            t_pal->full = false;
            t_pal->flt = nullptr;
            return;
""")
sub("""        e.valid = {};
        e.full = false;
        if (tex.cpsm != GS_PSM_CT32)
""","""        e.valid = {};
        e.full = false;
        e.flt = nullptr;
        if (tex.cpsm != GS_PSM_CT32)
""")
sub("""    template <bool kFb24, bool kZ24, int kTex, class Palette>
    __declspec(noinline) bool drawTriangleSimd(""","""    // A function, not a lambda: a lambda here would renumber the later ones, and their functions lose the compiler profile.
    inline bool texFSetting()
    {
        const char *v = std::getenv("PS2X_GS_TEXF");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-texf] bilinear 8-bit textures %s\\n", enabled ? "through a palette of floats" : "as before (PS2X_GS_TEXF=0)");
        return enabled;
    }
    inline const bool g_texF = texFSetting();
    // The colours of a complete palette as floats, R G B A. On the heap, only in threads that draw (see claude-tlsfit).
    __declspec(noinline) const float *floatPalette(PalEntry &e, uint32_t slot)
    {
        struct Table
        {
            alignas(64) float c[256][4];
        };
        static thread_local std::unique_ptr<Table[]> s;
        if (!s)
            s.reset(new Table[9]);
        float *const out = s[slot].c[0];
        for (uint32_t i = 0; i < 256u; i += 2u)
            _mm256_store_ps(out + i * 4u, _mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(e.colors.data() + i)))));
        e.flt = out;
        return out;
    }

    template <bool kFb24, bool kZ24, int kTex, class Palette>
    __declspec(noinline) bool drawTriangleSimd(""")
sub("""                palTab = palEntry().colors.data();
                palAll = true;
            }
""","""                palTab = palEntry().colors.data();
                palAll = true;
                if (linear && g_texF)
                    palF = palEntry().flt ? palEntry().flt : floatPalette(palEntry(), palSlot());
            }
""")
sub("""        bool palAll = false;
        __m256i pal16lo""","""        bool palAll = false;
        const float *palF = nullptr; // claude-texf
        __m256i pal16lo""")
sub("""                        const __m256i c00 = fetch(row0, col0);
""","""                        if (kTex == 2 && palF != nullptr)
                        {
                            // The range check above keeps every texel inside VRAM.
                            alignas(32) uint32_t r0[8], r1[8], k0[8], k1[8];
                            _mm256_store_si256(reinterpret_cast<__m256i *>(r0), row0);
                            _mm256_store_si256(reinterpret_cast<__m256i *>(r1), row1);
                            _mm256_store_si256(reinterpret_cast<__m256i *>(k0), col0);
                            _mm256_store_si256(reinterpret_cast<__m256i *>(k1), col1);
                            const uint8_t *const top8 = vram + 3;
                            auto texels = [&](const uint32_t *r, const uint32_t *k, int i) [[msvc::forceinline]]
                            {
                                const size_t p = static_cast<size_t>((top8 + static_cast<size_t>(r[i]) * 4u)[static_cast<size_t>(k[i]) * 4u]) * 4u;
                                const size_t q = static_cast<size_t>((top8 + static_cast<size_t>(r[i + 4]) * 4u)[static_cast<size_t>(k[i + 4]) * 4u]) * 4u;
                                return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(palF + p)), _mm_load_ps(palF + q), 1);
                            };
                            // bilinearChannel for the four channels of pixels i and i + 4 (rounding: see ringRow).
                            auto two = [&](int i, __m256 ax, __m256 ay) [[msvc::forceinline]]
                            {
                                const __m256 f00 = texels(r0, k0, i), f10 = texels(r0, k1, i), f01 = texels(r1, k0, i), f11 = texels(r1, k1, i);
                                const __m256 top = _mm256_add_ps(f00, _mm256_mul_ps(_mm256_sub_ps(f10, f00), ax));
                                const __m256 bottom = _mm256_add_ps(f01, _mm256_mul_ps(_mm256_sub_ps(f11, f01), ax));
                                const __m256 res = _mm256_add_ps(top, _mm256_mul_ps(_mm256_sub_ps(bottom, top), ay));
                                const __m256i n = _mm256_cvttps_epi32(res);
                                return _mm256_sub_epi32(n, _mm256_castps_si256(_mm256_cmp_ps(_mm256_sub_ps(res, _mm256_cvtepi32_ps(n)), half, _CMP_GE_OQ)));
                            };
                            const __m256i X = _mm256_packs_epi32(two(0, _mm256_shuffle_ps(fx, fx, 0x00), _mm256_shuffle_ps(fy, fy, 0x00)),
                                                                 two(1, _mm256_shuffle_ps(fx, fx, 0x55), _mm256_shuffle_ps(fy, fy, 0x55)));
                            const __m256i Y = _mm256_packs_epi32(two(2, _mm256_shuffle_ps(fx, fx, 0xAA), _mm256_shuffle_ps(fy, fy, 0xAA)),
                                                                 two(3, _mm256_shuffle_ps(fx, fx, 0xFF), _mm256_shuffle_ps(fy, fy, 0xFF)));
                            texel = _mm256_packus_epi16(X, Y);
                        }
                        else
                        {
                        const __m256i c00 = fetch(row0, col0);
""")
sub("""                                                                _mm256_slli_epi32(alpha, 24)));
                    }
""","""                                                                _mm256_slli_epi32(alpha, 24)));
                        }
                    }
""")
(h/'GS_CPU_BACKEND_texf.cpp').write_text(s,encoding='utf-8')
