"""GS_CPU_BACKEND_tight.cpp: patch_texf.py's version, whose 8-wide triangle rows also begin and end at the first and last pixel that can be covered.
Before, two pixels more on each side: a row of 4 pixels took two groups of 8. PS2X_GS_TIGHT=0 = as before."""
from pathlib import Path
import subprocess,sys
h=Path(__file__).resolve().parent; subprocess.run([sys.executable,'-I',str(h/'patch_texf.py')],check=True); s=(h/'GS_CPU_BACKEND_texf.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""    // The colours of a complete palette as floats""","""    // A function, not a lambda: a lambda here would renumber the later ones, and their functions lose the compiler profile.
    inline bool tightSetting()
    {
        const char *v = std::getenv("PS2X_GS_TIGHT");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-tight] triangle rows %s\\n", enabled ? "only as wide as they can be covered" : "with two pixels to spare (PS2X_GS_TIGHT=0)");
        return enabled;
    }
    inline const bool g_tight = tightSetting();
    // The edge test computes w0 and w1 in float from products of at most m0 and m1 (in weight units), w2 = 1 - w0 - w1: each of them is off by less
    // than 1e-6 * (1 + m0 + m1). Up to 4000 that is well inside the span's weight margin of 1e-2, so no pixel outside the span can pass.
    inline bool tightRows(const TriSetup &su)
    {
        if (!g_tight)
            return false;
        const double dx = std::max(std::fabs(static_cast<double>(su.minX) - su.fx2), std::fabs(static_cast<double>(su.maxX) + 1.0 - su.fx2));
        const double dy = std::max(std::fabs(static_cast<double>(su.minY) - su.fy2), std::fabs(static_cast<double>(su.maxY) + 1.0 - su.fy2));
        const double m = (std::fabs(static_cast<double>(su.fy1 - su.fy2)) + std::fabs(static_cast<double>(su.fy2 - su.fy0))) * dx +
                         (std::fabs(static_cast<double>(su.fx2 - su.fx1)) + std::fabs(static_cast<double>(su.fx0 - su.fx2))) * dy;
        return m * su.invAbsDenom <= 4000.0; // false for NaN
    }
    // The colours of a complete palette as floats""")
sub("""        constexpr float kEdgeEpsilon = 1.0e-4f;
        for (int y = nextMyRow(su.minY); y <= su.maxY; y = nextMyRow(y + 1))
""","""        constexpr float kEdgeEpsilon = 1.0e-4f;
        const bool tight = tightRows(su); // claude-tight
        for (int y = nextMyRow(su.minY); y <= su.maxY; y = nextMyRow(y + 1))
""")
sub("""            if (su.rasterSpan)
            {
                // drawTriangleFast's span narrowing, unchanged.
""","""            if (tight)
            {
                // The three weights are linear in x and y: where each reaches the limit in this row, all at once.
                const __m256d ws = _mm256_add_pd(edgeBase, _mm256_mul_pd(edgeSlope, _mm256_set1_pd(static_cast<double>(py) - static_cast<double>(su.fy2))));
                const __m256d at = _mm256_add_pd(_mm256_set1_pd(static_cast<double>(su.minX)), _mm256_mul_pd(_mm256_sub_pd(edgeLimit, ws), edgeInv));
                const __m256d from = _mm256_blendv_pd(_mm256_set1_pd(static_cast<double>(su.minX)), at, edgeUp);
                const __m256d to = _mm256_blendv_pd(at, _mm256_set1_pd(static_cast<double>(su.maxX)), edgeUp);
                const __m128d f2 = _mm_max_pd(_mm256_castpd256_pd128(from), _mm256_extractf128_pd(from, 1));
                const __m128d t2 = _mm_min_pd(_mm256_castpd256_pd128(to), _mm256_extractf128_pd(to, 1));
                const __m128d lo = _mm_max_sd(_mm_max_sd(f2, _mm_unpackhi_pd(f2, f2)), _mm_set_sd(static_cast<double>(su.minX)));
                const __m128d hi = _mm_min_sd(_mm_min_sd(t2, _mm_unpackhi_pd(t2, t2)), _mm_set_sd(static_cast<double>(su.maxX)));
                if (!_mm_comile_sd(lo, hi))
                    continue;
                rowMinX = _mm_cvttsd_si32(_mm_ceil_sd(lo, lo));
                rowMaxX = _mm_cvttsd_si32(hi); // hi >= 0: rounds down
                if (rowMinX > rowMaxX)
                    continue;
            }
            else if (su.rasterSpan)
            {
                // drawTriangleFast's span narrowing, unchanged.
""")
sub("""        const bool tight = tightRows(su); // claude-tight
""","""        // claude-tight. An edge that does not change along a row (dw/dx = 0) takes the old way.
        const bool tight = su.rasterSpan && su.dw0dx != 0.0 && su.dw1dx != 0.0 && su.dw2dx != 0.0 && tightRows(su);
        __m256d edgeBase{}, edgeSlope{}, edgeInv{}, edgeUp{};
        const __m256d edgeLimit = _mm256_set1_pd(-1.0e-4 - 1.0e-2); // kEdgeEpsilon + kSpanWeightMargin below
        if (tight)
        {
            const double px0 = static_cast<double>(su.minX) + 0.5 - su.fx2;
            const double b0 = static_cast<double>(su.fy1 - su.fy2) * px0 * su.spanScale, b1 = static_cast<double>(su.fy2 - su.fy0) * px0 * su.spanScale;
            const double s0 = static_cast<double>(su.fx2 - su.fx1) * su.spanScale, s1 = static_cast<double>(su.fx0 - su.fx2) * su.spanScale;
            const __m256d d = _mm256_setr_pd(su.dw0dx, su.dw1dx, su.dw2dx, su.dw2dx);
            edgeBase = _mm256_setr_pd(b0, b1, 1.0 - b0 - b1, 1.0 - b0 - b1);
            edgeSlope = _mm256_setr_pd(s0, s1, -s0 - s1, -s0 - s1);
            edgeInv = _mm256_div_pd(_mm256_set1_pd(1.0), d);
            edgeUp = _mm256_cmp_pd(d, _mm256_setzero_pd(), _CMP_GT_OQ);
        }
""")
(h/'GS_CPU_BACKEND_tight.cpp').write_text(s,encoding='utf-8')
