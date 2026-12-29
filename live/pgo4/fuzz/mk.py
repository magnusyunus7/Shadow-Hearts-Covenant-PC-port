import re
src=open('../claude-swgs/GS_CPU_BACKEND_tight.cpp',encoding='utf-8',newline='').read()
nl='\r\n' if '\r\n' in src else '\n'
def rep(s,a,b,n=1):
    a=a.replace('\n',nl); b=b.replace('\n',nl)
    assert s.count(a)==n,(s.count(a),a); return s.replace(a,b)
def out(name,s): open(name,'w',encoding='utf-8',newline='').write(s)
out('b_tight.cpp',src)
# counters + direct check of the row bounds
c=src
c=rep(c,'    inline const bool g_tight = tightSetting();\n','''    inline const bool g_tight = tightSetting();
}
extern "C" __declspec(dllexport) uint64_t g_fz[64] = {};
extern "C" __declspec(dllexport) double g_fzMax[4] = {-1e9, 0, 0, 0};
namespace fastras
{
''')
c=rep(c,'        __m256d edgeBase{}, edgeSlope{}, edgeInv{}, edgeUp{};\n','''        __m256d edgeBase{}, edgeSlope{}, edgeInv{}, edgeUp{};
        ++g_fz[tight ? 0 : 1];
        if (!tight && su.dw0dx != 0.0 && su.dw1dx != 0.0 && su.dw2dx != 0.0) ++g_fz[2]; // refused by the error bound
        ++g_fz[16 + kTex * 2 + (kTex != 0 && linear ? 1 : 0)];
        if (palF != nullptr) ++g_fz[3];
        if (ring) ++g_fz[4];
        if (tight && ring) ++g_fz[5];
        auto fzCheck = [&](int y, int from, int to) // the pixels from..to are left out: how near does any come to being drawn?
        {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = from; x <= to; ++x)
            {
                const float px = static_cast<float>(x) + 0.5f;
                const float w0 = (((su.fy1 - su.fy2) * (px - su.fx2) + (su.fx2 - su.fx1) * (py - su.fy2)) * su.winding) * su.invAbsDenom;
                const float w1 = (((su.fy2 - su.fy0) * (px - su.fx2) + (su.fx0 - su.fx2) * (py - su.fy2)) * su.winding) * su.invAbsDenom;
                const float w2 = 1.0f - w0 - w1;
                ++g_fz[9];
                const double m = std::min({w0, w1, w2});
                if (m > g_fzMax[0]) g_fzMax[0] = m;
                if (!(w0 < -1.0e-4f || w1 < -1.0e-4f || w2 < -1.0e-4f)) ++g_fz[10];
            }
        };
''')
c=rep(c,'''                if (!_mm_comile_sd(lo, hi))
                    continue;
''','''                ++g_fz[6];
                if (!_mm_comile_sd(lo, hi))
                {
                    ++g_fz[7]; fzCheck(y, su.minX, su.maxX);
                    continue;
                }
''')
c=rep(c,'''                if (rowMinX > rowMaxX)
                    continue;
            }
            else if (su.rasterSpan)
''','''                if (rowMinX > rowMaxX)
                {
                    ++g_fz[7]; fzCheck(y, su.minX, su.maxX);
                    continue;
                }
                fzCheck(y, su.minX, rowMinX - 1); fzCheck(y, rowMaxX + 1, su.maxX);
                g_fz[8] += rowMaxX - rowMinX + 1;
            }
            else if (su.rasterSpan)
''')
c=rep(c,'''                __m256i r, g, b, a;
                if (iip)
''','''                g_fz[32 + kTex * 2 + (kTex != 0 && linear ? 1 : 0)] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(live))));
                if (palF != nullptr) ++g_fz[11];
                __m256i r, g, b, a;
                if (iip)
''')
c=rep(c,'''                ++groups;
''','''                ++groups;
                g_fz[12] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(live))));
''')
out('b_count.cpp',c)
# planted errors
lim='_mm256_set1_pd(-1.0e-4 - 1.0e-2); // kEdgeEpsilon'
out('b_p1.cpp',rep(src,lim,'_mm256_set1_pd(+1.0e-3); // kEdgeEpsilon'))
out('b_p2.cpp',rep(src,'_mm256_cvtepi32_ps(n)), half, _CMP_GE_OQ)));','_mm256_cvtepi32_ps(n)), half, _CMP_GT_OQ)));'))
out('b_p3.cpp',rep(src,'''        e.full = false;
        e.flt = nullptr;
''','''        e.full = false;
'''))
rsp=open('../claude-swgs/b_tight.rsp').read()
for n in ('tight','count','p1','p2','p3'):
    open('b_%s.rsp'%n,'w').write(rsp.replace('/Fob_tight.obj','/Fob_%s.obj'%n).replace('/Fdb_tight.pdb','/Fdb_%s.pdb'%n).replace('GS_CPU_BACKEND_tight.cpp','b_%s.cpp'%n))
