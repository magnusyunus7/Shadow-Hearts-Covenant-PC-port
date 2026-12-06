# Writes this folder's GS_CPU_BACKEND.cpp: claude-titletri's plus an 8-wide (AVX2) span path for
# fastras::drawTriangleFast (simd_tri.inc). Bit-identical output; used in parallel runs for every
# texture kind except the generic SampleTexture one; PS2X_GS_SIMD_TRI=0 turns it off.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-titletri' / 'GS_CPU_BACKEND.cpp').read_text()
inc = (here / 'simd_tri.inc').read_text()


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


# 1. AVX2 intrinsics.
sub('#include <emmintrin.h>\n', '#include <emmintrin.h>\n#include <immintrin.h>\n')

# 2. The 8-wide code, just before drawTriangleFast's namespace block.
anchor = 'namespace fastras\n{\n    // The triangle fast path (see GSCpuBackend::DrawTriangle)'
sub(anchor, inc + '\n' + anchor)

# 3. drawTriangleFast: try the 8-wide path first inside the format dispatch.
old = '''        constexpr int kTex = decltype(texTag)::value;
        PixelWriter<kFb24, kZ24> writer;
        writer.init(state, vram);
        const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);
'''
new = '''        constexpr int kTex = decltype(texTag)::value;
        if (simdTri())
        {
            if constexpr (kTex == 1)
                simdCount(kSimdGeneric);
            else if (serialCache != nullptr)
                simdCount(kSimdSerial);
            else
            {
                const TriSetup su{minX, maxX, minY, maxY, fx0, fy0, fx1, fy1, fx2, fy2, winding, invAbsDenom, std::fabs(denom),
                                  spanScale, dw0dx, dw1dx, dw2dx, s_rasterSpan, ztestMethod};
                if (drawTriangleSimd<kFb24, kZ24, kTex>(su, state, v0, v1, v2, vram, palette))
                    return;
            }
        }
        PixelWriter<kFb24, kZ24> writer;
        writer.init(state, vram);
        const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);
'''
sub(old, new)

(here / 'GS_CPU_BACKEND.cpp').write_text(src)
print('wrote', here / 'GS_CPU_BACKEND.cpp')
