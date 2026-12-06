# Writes this folder's GS_CPU_BACKEND.cpp: claude-titlesimd's, but T4HL/T4HH/T8H texture uploads
# (the title screen re-uploads ~0.5 MB of T4HH every frame) write 8 pixels at a time with AVX2.
# In PSMCT32 pages the 8 pixels of an 8-aligned column group of one row are the words
# base+{0,1,4,5,8,9,12,13} of one block, so one masked load/store pair per 4 words replaces 8
# swizzle lookups and byte read-modify-writes. Masked loads/stores touch only this row's words
# (the others belong to the neighbouring row, which another upload thread may be writing).
# Same bytes as before. PS2X_GS_UPLOAD_SIMD=0 = old loops.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-titlesimd' / 'GS_CPU_BACKEND.cpp').read_text()


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:100], src.count(old))
    src = src.replace(old, new)


helper = r'''    // claude-t4upload: one row segment of a T8H (kKind 0), T4HL (1) or T4HH (2) upload: n pixels
    // from column x, input starting at a byte boundary (pixel 2i = low nibble of in[i] for T4).
    inline const bool g_uploadSimd = []
    {
        const char *v = std::getenv("PS2X_GS_UPLOAD_SIMD");
        const bool on = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-upload] T4HL/T4HH/T8H uploads 8 pixels at a time %s\n",
                     on ? "on" : "off (PS2X_GS_UPLOAD_SIMD=0)");
        return on;
    }();

    // The layout the 8-pixel groups rely on, checked once against the swizzle table.
    inline bool uploadGroupsOk()
    {
        static const bool ok = []
        {
            static constexpr uint32_t kCX[8] = {0u, 1u, 4u, 5u, 8u, 9u, 12u, 13u};
            for (uint32_t b = 0; b < 32u; ++b)
                for (uint32_t y = 0; y < 32u; ++y)
                    for (uint32_t x = 0; x < 64u; ++x)
                    {
                        const uint32_t base = fastras::g_pageC32[b][y][x & ~7u];
                        if (fastras::g_pageC32[b][y][x] != base + kCX[x & 7u] || (base & 63u) + 13u > 63u)
                        {
                            std::fprintf(stderr, "[gs-upload] unexpected PSMCT32 layout at b=%u y=%u x=%u: 8-pixel uploads off\n", b, y, x);
                            return false;
                        }
                    }
            return true;
        }();
        return ok;
    }

    template <int kKind>
    inline void uploadRowH(const fastras::Row32 &row, uint8_t *vram, uint32_t x, const uint8_t *in, uint32_t n)
    {
        constexpr uint32_t kMask32 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        constexpr uint32_t kMask8 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
        constexpr int kShift = kKind == 2 ? 4 : 0;
        constexpr uint8_t kKeep = static_cast<uint8_t>(~(0x0Fu << kShift));
        const auto scalarPixel = [&](uint32_t k) [[msvc::forceinline]]
        {
            uint8_t &b = vram[(row.pixel(x + k) * 4u + 3u) & kMask8];
            if constexpr (kKind == 0)
                b = in[k];
            else
            {
                const uint8_t packed = in[k >> 1];
                const uint8_t v = (k & 1u) != 0u ? static_cast<uint8_t>(packed >> 4u) : static_cast<uint8_t>(packed & 0x0Fu);
                b = static_cast<uint8_t>((b & kKeep) | (v << kShift));
            }
        };
        uint32_t i = 0;
        if (g_uploadSimd && uploadGroupsOk() && (kKind == 0 || (x & 1u) == 0u))
        {
            const uint32_t head = std::min(n, (8u - (x & 7u)) & 7u);
            for (; i < head; ++i)
                scalarPixel(i);
            const __m256i lanes = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
            const __m256i keep = _mm256_set1_epi32(kKind == 0 ? 0x00FFFFFF : kKind == 1 ? static_cast<int>(0xF0FFFFFFu) : 0x0FFFFFFF);
            for (; i + 8u <= n; i += 8u)
            {
                uint8_t *const p = vram + ((row.pixel(x + i) * 4u) & kMask32);
                __m256i v0, v1;
                if constexpr (kKind == 0)
                {
                    const __m256i bytes = _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(in + i)));
                    v0 = _mm256_slli_epi32(_mm256_permutevar8x32_epi32(bytes, _mm256_setr_epi32(0, 1, 0, 0, 2, 3, 0, 0)), 24);
                    v1 = _mm256_slli_epi32(_mm256_permutevar8x32_epi32(bytes, _mm256_setr_epi32(4, 5, 0, 0, 6, 7, 0, 0)), 24);
                }
                else
                {
                    uint32_t packed;
                    std::memcpy(&packed, in + i / 2u, sizeof(packed));
                    const __m256i b = _mm256_set1_epi32(static_cast<int>(packed));
                    const __m256i nib = _mm256_set1_epi32(0x0F);
                    constexpr int kTop = kKind == 2 ? 28 : 24;
                    v0 = _mm256_slli_epi32(_mm256_and_si256(_mm256_srlv_epi32(b, _mm256_setr_epi32(0, 4, 0, 0, 8, 12, 0, 0)), nib), kTop);
                    v1 = _mm256_slli_epi32(_mm256_and_si256(_mm256_srlv_epi32(b, _mm256_setr_epi32(16, 20, 0, 0, 24, 28, 0, 0)), nib), kTop);
                }
                __m256i w0 = _mm256_maskload_epi32(reinterpret_cast<const int *>(p), lanes);
                __m256i w1 = _mm256_maskload_epi32(reinterpret_cast<const int *>(p + 32), lanes);
                w0 = _mm256_or_si256(_mm256_and_si256(w0, keep), v0);
                w1 = _mm256_or_si256(_mm256_and_si256(w1, keep), v1);
                _mm256_maskstore_epi32(reinterpret_cast<int *>(p), lanes, w0);
                _mm256_maskstore_epi32(reinterpret_cast<int *>(p + 32), lanes, w1);
            }
        }
        for (; i < n; ++i)
            scalarPixel(i);
    }

    class UploadPool
'''
sub('    class UploadPool\n', helper)

# Parallel whole-row path.
sub('''                if (psmCopy == GS_PSM_T8H)
                {
                    for (uint32_t i = 0; i < rrw; ++i)
                        vram[(row.pixel(dsax + i) * 4u + 3u) & kMask8] = in[i];
                    return;
                }
                for (uint32_t i = 0; i < rowBytes; ++i)
                {
                    const uint8_t packed = in[i];
                    uint8_t &b0 = vram[(row.pixel(dsax + 2u * i) * 4u + 3u) & kMask8];
                    b0 = static_cast<uint8_t>((b0 & keep) | ((packed & 0x0Fu) << shift));
                    uint8_t &b1 = vram[(row.pixel(dsax + 2u * i + 1u) * 4u + 3u) & kMask8];
                    b1 = static_cast<uint8_t>((b1 & keep) | ((packed >> 4u) << shift));
                }
            });''', '''                if (psmCopy == GS_PSM_T8H)
                    uploadRowH<0>(row, vram, dsax, in, rrw);
                else if (psmCopy == GS_PSM_T4HL)
                    uploadRowH<1>(row, vram, dsax, in, rrw);
                else
                    uploadRowH<2>(row, vram, dsax, in, rrw);
                (void)keep;
                (void)shift;
            });''')

# Row segments on the GS thread: T8H.
sub('''                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    for (uint32_t i = 0; i < n; ++i)
                        vram[(row.pixel(x + i) * 4u + 3u) & kMask8] = data[offset + i];
                    offset += n;''', '''                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    uploadRowH<0>(row, vram, m_transferState.x, data + offset, n);
                    offset += n;''')

# Row segments on the GS thread: T4HL/T4HH.
sub('''                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    const int shift = dpsm == GS_PSM_T4HH ? 4 : 0;
                    const uint8_t keep = static_cast<uint8_t>(~(0x0Fu << shift));
                    for (uint32_t i = 0; i < k; ++i)
                    {
                        const uint8_t packed = data[offset + i];
                        uint8_t &b0 = vram[(row.pixel(x + 2u * i) * 4u + 3u) & kMask8];
                        b0 = static_cast<uint8_t>((b0 & keep) | ((packed & 0x0Fu) << shift));
                        uint8_t &b1 = vram[(row.pixel(x + 2u * i + 1u) * 4u + 3u) & kMask8];
                        b1 = static_cast<uint8_t>((b1 & keep) | ((packed >> 4u) << shift));
                    }
                    offset += k;''', '''                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    if (dpsm == GS_PSM_T4HH)
                        uploadRowH<2>(row, vram, m_transferState.x, data + offset, 2u * k);
                    else
                        uploadRowH<1>(row, vram, m_transferState.x, data + offset, 2u * k);
                    offset += k;''')

(here / 'GS_CPU_BACKEND.cpp').write_text(src)
print('wrote', here / 'GS_CPU_BACKEND.cpp')
