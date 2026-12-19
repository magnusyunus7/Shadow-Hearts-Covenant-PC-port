# patch_ringskip.py (claude-ringskip, after claude-boss's patch_ring.py): more than half of the pixels of the glow
# layers are transparent (source alpha 0 after MODULATE), and (A - B) * As + Cd is Cd there. Groups of 8 pixels whose
# texels are all of that kind are left out: no colour work, no store. Same pixels; PS2X_GS_RING_SKIP=0 = as before.
from pathlib import Path
p = Path('GS_CPU_BACKEND.cpp'); t = p.read_text()
def rep(old, new):
    global t
    assert t.count(old) == 1, (t.count(old), old[:80])
    t = t.replace(old, new)
rep('''    inline bool ringTri()
    {''', '''    inline bool ringSkip()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GS_RING_SKIP");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-ring] transparent parts of glow layers %s\\n", enabled ? "left out" : "drawn as before (PS2X_GS_RING_SKIP=0)");
            return enabled;
        }();
        return on;
    }
    inline std::atomic<uint64_t> g_ringGroups{0}, g_ringEmpty{0}; // PS2X_GS_SIMD_STATS=1

    inline bool ringTri()
    {''')
rep('''            const float(*const pairs)[8] = rs->pairs;
            for (int x = xBegin & ~7; x <= xEnd; x += 8)
            {''', '''            const float(*const pairs)[8] = rs->pairs;
            // seen: the bits of a cell that are 0 when both its palette entries are among the first 16, 8, 4, 2 or 1 and
            // all of those give As = 0. A filtered alpha is never above the highest of its texels. 0 = leave nothing out.
            uint32_t seen = 0u;
            bool leaveOut = false;
            if (csel == 0u && dsel == 1u && tcc && !ringZWrite && ringSkip())
            {
                const uint32_t top = iip ? 255u : static_cast<uint32_t>(v2.a);
                uint32_t n = 0u;
                while (n < 16u && ((rs->pal[n] >> 24) * top) >> 7 == 0u)
                    ++n;
                leaveOut = n != 0u;
                const uint32_t low = n >= 16u ? 15u : n >= 8u ? 7u : n >= 4u ? 3u : n >= 2u ? 1u : 0u;
                seen = 0xFFu & ~(low * 17u);
            }
            uint64_t groups = 0, empty = 0;
            for (int x = xBegin & ~7; x <= xEnd; x += 8)
            {''')
rep('''                // bilinearChannel for the four channels of pixels i and j.
                auto two =''', '''                ++groups;
                if (leaveOut && ((codes[at0[0]] | codes[at1[0]] | codes[at0[7]] | codes[at1[7]]) & seen) == 0u &&
                    ((codes[at0[1]] | codes[at0[2]] | codes[at0[3]] | codes[at0[4]] | codes[at0[5]] | codes[at0[6]] |
                      codes[at1[1]] | codes[at1[2]] | codes[at1[3]] | codes[at1[4]] | codes[at1[5]] | codes[at1[6]]) & seen) == 0u)
                {
                    ++empty;
                    continue;
                }
                // bilinearChannel for the four channels of pixels i and j.
                auto two =''')
rep('''                        store32(vram + zAt + kOff + static_cast<uint32_t>(kSwzCX[i]) * 4u, zo[i]);
                    }
                }
            }
        };
''', '''                        store32(vram + zAt + kOff + static_cast<uint32_t>(kSwzCX[i]) * 4u, zo[i]);
                    }
                }
            }
            if (g_simdStats)
            {
                g_ringGroups.fetch_add(groups, std::memory_order_relaxed);
                g_ringEmpty.fetch_add(empty, std::memory_order_relaxed);
            }
        };
''')
rep('''"[gs-ring] %llu triangles\\n", static_cast<unsigned long long>(n));''', '''"[gs-ring] %llu triangles, %llu pixel groups, %llu left out\\n", static_cast<unsigned long long>(n),
                                     static_cast<unsigned long long>(g_ringGroups.load()), static_cast<unsigned long long>(g_ringEmpty.load()));''')
# The general row (layers too small for the glow row use it, with the same test: never, RGB only).
rep('''        const bool zUsed = depthRead || depthWrite;
        if (zUsed)
        {
            // z as uint32''', '''        const bool zUsed = depthRead || depthWrite;
        // An alpha test that never passes writes no Z unless AFAIL is ZB_ONLY. The checks below still go by depthWrite.
        const bool zWrites = depthWrite && !(ringSkip() && ate && atst == 0u && afail != 2u);
        if (zUsed)
        {
            // z as uint32''')
rep('''        const uint32_t dsel = static_cast<uint32_t>((alphaReg >> 6) & 3u);
''', '''        const uint32_t dsel = static_cast<uint32_t>((alphaReg >> 6) & 3u);
        // A pixel with As = 0 keeps the frame, (A - B) * As + Cd, when no Z and no alpha is written with it.
        const bool clearKeeps = kFb24 && abe && !pabe && csel == 0u && dsel == 1u && !zWrites && ringSkip();
''')
i = t.index('const __m256i vxLimit = _mm256_set1_epi32(xEnd + 1);'); j = t.index('// ---- end claude-titlesimd', i)
row = t[i:j]
def rr(old, new, n=1):
    global row
    assert row.count(old) == n, (row.count(old), old[:80])
    row = row.replace(old, new)
rr('if (zUsed)', 'if (depthRead || zWrites)')
rr('(depthWrite && kZ24)', '(zWrites && kZ24)')
rr('if (depthWrite)', 'if (zWrites)')
rr('depthWrite ? static_cast<uint32_t>', 'zWrites ? static_cast<uint32_t>')
rr('''                        texel = _mm256_or_si256(_mm256_or_si256(bilinearChannel<0>(''', '''                        const __m256i alpha = bilinearChannel<24>(c00, c10, c01, c11, fx, fy);
                        if (clearKeeps && tfx == 0u && tcc && _mm256_testz_si256(_mm256_srli_epi32(_mm256_mullo_epi32(alpha, a), 7), live))
                            continue;
                        texel = _mm256_or_si256(_mm256_or_si256(bilinearChannel<0>(''')
rr('_mm256_slli_epi32(bilinearChannel<24>(c00, c10, c01, c11, fx, fy), 24)', '_mm256_slli_epi32(alpha, 24)')
rr('''                // PixelWriter::write
                if (fge)''', '''                if (clearKeeps && _mm256_testz_si256(a, live))
                    continue;

                // PixelWriter::write
                if (fge)''')
assert 'depthWrite' not in row and 'zUsed' not in row
t = t[:i] + row + t[j:]
p.write_text(t); print('patched')
