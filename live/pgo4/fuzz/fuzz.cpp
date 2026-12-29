// fuzz.exe <a.dll> <b.dll> <seed> <seconds> [scalar]
// Random triangles through two GS backends, each into its own video memory; all 4 MB compared after every batch.
// A batch that differs is played again draw by draw and the first draw that differs is printed.
// "scalar": the first DLL draws without the 8-wide code (PS2X_GS_SIMD_TRI=0).
#include "runtime/gs/gs_types.h"
#include <windows.h>
#include <malloc.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

struct Lib
{
    void (*init)(uint8_t *);
    void (*run)(uint64_t);
    void (*draw)(const GSPrimitiveBatch *, uint32_t, const uint16_t *, int);
    uint64_t *cnt;
    double *mx;
    uint8_t *vram;
};
static constexpr size_t kVram = 4u << 20;
static Lib load(const char *name)
{
    HMODULE m = LoadLibraryA(name);
    if (!m) { printf("cannot load %s (%lu)\n", name, GetLastError()); exit(2); }
    Lib l{};
    l.init = (void (*)(uint8_t *))GetProcAddress(m, "fzInit");
    l.run = (void (*)(uint64_t))GetProcAddress(m, "fzRun");
    l.draw = (void (*)(const GSPrimitiveBatch *, uint32_t, const uint16_t *, int))GetProcAddress(m, "fzDraw");
    l.cnt = (uint64_t *)GetProcAddress(m, "g_fz");
    l.mx = (double *)GetProcAddress(m, "g_fzMax");
    l.vram = (uint8_t *)_aligned_malloc(kVram + 64, 4096);
    l.init(l.vram);
    return l;
}
static uint64_t g_s;
static uint64_t rnd()
{
    uint64_t z = (g_s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static int ri(int a, int b) { return a + static_cast<int>(rnd() % static_cast<uint64_t>(b - a + 1)); }
static bool p(int pct) { return static_cast<int>(rnd() % 100u) < pct; }
static float rf() { return static_cast<float>(rnd() >> 40) / 16777216.0f; }
template <size_t N> static int pick(const int (&a)[N]) { return a[rnd() % N]; }

struct Cmd
{
    GSPrimitiveBatch b;
    int clut;
    uint8_t n;      // rows are shared out among this many threads
    uint8_t newRun; // palettes may have changed before this one
    uint8_t shape, tex;
};
static const char *const kShape[] = {"tiny", "small", "medium", "huge", "thin", "nearly horizontal", "nearly vertical", "degenerate", "at the limits", "level/upright edges"};
static constexpr int kShapes = 10;
static const char *const kTexName[] = {"none", "other", "T8H", "CT32", "CT24", "T5HH", "T4HL", "CT16"};
// palettes: [version][slot]; a version changes with a run
alignas(1024) static uint16_t g_clut[64][512];

static GSDrawState g_st;
static char g_focus = 0; // FOCUS=g glow layers with awkward Q, t bilinear T8H, b triangles near the error bound
static int g_texKind;
static void newState()
{
    GSDrawState s{};
    auto &c = s.context;
    c.frame.psm = p(50) ? GS_PSM_CT24 : GS_PSM_CT32;
    if (p(3)) c.frame.psm = GS_PSM_CT16;
    c.frame.fbw = pick({1, 2, 4, 8, 8, 8, 8, 10, 16, 20, 32});
    c.frame.fbp = p(80) ? ri(0, 200) : ri(0, 511);
    c.frame.fbmsk = p(70) ? 0u : p(50) ? 0xFF000000u : p(50) ? 0x00FFFFFFu : static_cast<uint32_t>(rnd());
    c.zbuf.psm = p(50) ? GS_PSM_Z24 : GS_PSM_Z32;
    if (p(2)) c.zbuf.psm = GS_PSM_Z16;
    c.zbuf.zbp = p(80) ? ri(200, 400) : ri(0, 511);
    c.zbuf.zmask = p(40);
    int w = std::min<int>(c.frame.fbw * 64, 2048), h = pick({32, 128, 256, 448, 448, 448, 1024, 2048});
    if (p(50)) { c.scissor.x0 = 0; c.scissor.x1 = static_cast<uint16_t>(w - 1); c.scissor.y0 = 0; c.scissor.y1 = static_cast<uint16_t>(h - 1); }
    else
    {
        int a = ri(0, w - 1), b = ri(0, w - 1), d = ri(0, h - 1), e = ri(0, h - 1);
        if (!p(4)) { if (a > b) std::swap(a, b); if (d > e) std::swap(d, e); }
        c.scissor.x0 = static_cast<uint16_t>(a); c.scissor.x1 = static_cast<uint16_t>(b);
        c.scissor.y0 = static_cast<uint16_t>(d); c.scissor.y1 = static_cast<uint16_t>(e);
    }
    c.xyoffset.ofx = static_cast<uint16_t>(p(60) ? 1792 * 16 : p(50) ? 0 : ri(0, 40000));
    c.xyoffset.ofy = static_cast<uint16_t>(p(60) ? 1824 * 16 : p(50) ? 0 : ri(0, 40000));
    uint64_t t = 0;
    if (p(50)) t |= 1ull | static_cast<uint64_t>(ri(0, 7)) << 1 | static_cast<uint64_t>(p(50) ? pick({0, 1, 2, 127, 128, 129, 255}) : ri(0, 255)) << 4 | static_cast<uint64_t>(ri(0, 3)) << 12;
    if (p(15)) t |= 1ull << 14 | static_cast<uint64_t>(ri(0, 1)) << 15;
    if (p(85)) t |= 1ull << 16 | static_cast<uint64_t>(pick({0, 1, 1, 1, 2, 2, 2, 2, 3, 3})) << 17;
    c.test = t;
    c.alpha = p(60) ? static_cast<uint64_t>(pick({0x44, 0x48, 0x42, 0x64, 0x68, 0x54, 0x88, 0x49})) | static_cast<uint64_t>(ri(0, 255)) << 32 : (rnd() & 0xFF000000FFull);
    c.fba = p(10) ? 1u : 0u;
    s.prim.iip = p(60); s.prim.tme = p(90); s.prim.fge = p(20); s.prim.abe = p(60); s.prim.fst = p(35);
    s.pabe = p(7);
    s.texa.ta0 = static_cast<uint8_t>(p(50) ? 0x80 : ri(0, 255)); s.texa.ta1 = static_cast<uint8_t>(ri(0, 255)); s.texa.aem = p(40);
    s.fogR = static_cast<uint8_t>(rnd()); s.fogG = static_cast<uint8_t>(rnd()); s.fogB = static_cast<uint8_t>(rnd());
    s.linearFilter = p(75);
    auto &x = c.tex0;
    static const int psms[] = {GS_PSM_T8H, GS_PSM_T8H, GS_PSM_T8H, GS_PSM_T8H, GS_PSM_T8H, GS_PSM_T8H, GS_PSM_T4HL, GS_PSM_T4HL, GS_PSM_T4HH, GS_PSM_T4HH, GS_PSM_CT32, GS_PSM_CT24, GS_PSM_CT16, GS_PSM_CT16S, GS_PSM_T8, GS_PSM_T4};
    x.psm = static_cast<uint8_t>(pick(psms));
    x.tbp0 = p(70) ? ri(400 * 32, 500 * 32) : p(70) ? ri(0, 16383) : static_cast<uint32_t>(c.frame.fbp * 32 + ri(0, 63)); // some on the target
    if (p(50)) x.tbp0 &= ~31u;
    x.tbw = static_cast<uint8_t>(pick({1, 2, 2, 4, 4, 8, 8, 16, 0}));
    x.tw = static_cast<uint8_t>(pick({0, 2, 3, 4, 5, 6, 6, 7, 7, 8, 8, 9, 10})); x.th = static_cast<uint8_t>(pick({0, 2, 3, 4, 5, 6, 6, 7, 7, 8, 8, 9, 10}));
    if (p(60)) { x.tw = std::min<uint8_t>(x.tw, 7); x.th = std::min<uint8_t>(x.th, 7); }
    x.tcc = p(75); x.tfx = static_cast<uint8_t>(p(60) ? 0 : ri(0, 3));
    x.cpsm = static_cast<uint8_t>(p(75) ? GS_PSM_CT32 : pick({GS_PSM_CT24, GS_PSM_CT16, GS_PSM_CT16S}));
    x.csm = p(15); x.csa = static_cast<uint8_t>(p(75) ? 0 : ri(0, 31));
    s.textureWidth = static_cast<uint16_t>(1u << std::min<int>(x.tw, 10)); s.textureHeight = static_cast<uint16_t>(1u << std::min<int>(x.th, 10));
    uint64_t cl = static_cast<uint64_t>(p(70) ? ri(0, 1) : ri(0, 3)) | static_cast<uint64_t>(p(70) ? ri(0, 1) : ri(0, 3)) << 2;
    for (int i = 0; i < 4; ++i)
        cl |= static_cast<uint64_t>(p(60) ? ri(0, 127) : ri(0, 1023)) << (4 + 10 * i);
    c.clamp = cl;
    if (g_focus == 't') { x.psm = GS_PSM_T8H; s.linearFilter = true; s.prim.tme = true; x.cpsm = GS_PSM_CT32; if (x.csa < 8) x.csa = 0; }
    if (g_focus == 'g' || (!g_focus && p(25))) // the glow layers' own rows (T4H on a CT24 target)
    {
        c.frame.psm = GS_PSM_CT24; c.frame.fbmsk = 0; x.psm = p(50) ? GS_PSM_T4HL : GS_PSM_T4HH; s.linearFilter = true; x.tfx = 0;
        s.prim.tme = true; s.prim.abe = true; s.pabe = false; s.prim.fge = false;
        c.test = (c.test & ~0xFFFFull) | (p(50) ? 0ull : p(50) ? 3ull : (1ull | static_cast<uint64_t>(p(50) ? 1 : 3) << 12));
        x.tw = static_cast<uint8_t>(ri(3, 7)); x.th = static_cast<uint8_t>(ri(1, 14 - x.tw > 7 ? 7 : 14 - x.tw)); c.clamp &= ~0xAull;
        s.textureWidth = static_cast<uint16_t>(1u << x.tw); s.textureHeight = static_cast<uint16_t>(1u << x.th);
        x.tbw = static_cast<uint8_t>(ri(1, 2)); x.tbp0 = ri(420, 480) * 32;
    }
    g_st = s;
    g_texKind = !s.prim.tme ? 0 : x.psm == GS_PSM_T8H ? 2 : x.psm == GS_PSM_CT32 ? 3 : x.psm == GS_PSM_CT24 ? 4 : x.psm == GS_PSM_T4HH ? 5 : x.psm == GS_PSM_T4HL ? 6 : x.psm == GS_PSM_CT16 ? 7 : 1;
}
static float weird()
{
    switch (rnd() % 10u)
    {
    case 0: return 0.0f;
    case 1: return -rf();
    case 2: return 1.0e-40f * rf();
    case 3: return 1.0e-6f * rf();
    case 4: return 1.0e30f * rf();
    case 5: return -1.0e30f * rf();
    case 6: return 1.0e-8f;
    case 7: return 3.4e38f;
    case 8: return 1.0e-20f;
    default: return 5000.0f * (rf() - 0.5f);
    }
}
static int g_attr, g_zmode;
static void attributes(GSVertex &v)
{
    v.r = static_cast<uint8_t>(p(20) ? 255 : rnd()); v.g = static_cast<uint8_t>(rnd()); v.b = static_cast<uint8_t>(rnd()); v.a = static_cast<uint8_t>(p(40) ? 128 : rnd());
    v.fog = static_cast<uint8_t>(rnd());
    switch (g_zmode)
    {
    case 0: v.z = static_cast<double>(rnd() & 0xFFFFFFFFull); break;
    case 1: v.z = static_cast<double>(rnd() & 0xFFFFFFull); break;
    case 2: v.z = p(50) ? 4294967295.0 : 0.0; break;
    default: v.z = 1000000.0 + static_cast<double>(rnd() & 0xFFu); break;
    }
    switch (g_attr)
    {
    case 0: // as a game: moderate Q
    {
        const float q = 0.2f + rf();
        v.q = q; v.s = (rf() * 3.0f - 1.0f) * q; v.t = (rf() * 3.0f - 1.0f) * q;
        break;
    }
    case 1: v.q = 1.0f; v.s = rf(); v.t = rf(); break;
    case 2: v.q = p(50) ? weird() : 1.0e-5f * rf(); v.s = weird(); v.t = weird(); break;
    case 3: v.q = 1.0e-3f + (p(50) ? 100.0f * rf() : 0.0f); v.s = rf() * 2.0f; v.t = rf() * 2.0f; break; // steep perspective
    case 4: v.q = 2.0f * rf() - 0.5f; v.s = rf() * 4.0f - 2.0f; v.t = rf() * 4.0f - 2.0f; break;           // Q changes sign inside
    default: v.q = 1.0e-6f * (1.0f + 20.0f * rf()); v.s = v.q * 3.0f * rf(); v.t = v.q * 3.0f * rf(); break;
    }
    if (g_attr == 2) { v.u = static_cast<uint16_t>(rnd()); v.v = static_cast<uint16_t>(rnd()); }
    else { v.u = static_cast<uint16_t>(rnd() % (g_st.textureWidth * 24u)); v.v = static_cast<uint16_t>(rnd() % (g_st.textureHeight * 24u)); }
}
static uint16_t c16(double v) { return static_cast<uint16_t>(std::clamp(v, 0.0, 65535.0)); }
// raw 12.4 positions of the next vertices of a shape around (cx, cy)
static void position(int shape, int i, double cx, double cy, double ang, double size, GSVertex &v)
{
    double x = cx, y = cy;
    const double r1 = rf() * 2.0 - 1.0, r2 = rf() * 2.0 - 1.0;
    switch (shape)
    {
    case 0: x += r1 * 32; y += r2 * 32; break;
    case 1: x += r1 * 400; y += r2 * 400; break;
    case 2: x += r1 * 2400; y += r2 * 2400; break;
    case 3: x += r1 * 40000; y += r2 * 40000; break;
    case 4: { const double l = r1 * size, d = r2 * 12; x += std::cos(ang) * l - std::sin(ang) * d; y += std::sin(ang) * l + std::cos(ang) * d; break; }
    case 5: x += r1 * size; y += r2 * 10; break;
    case 6: x += r1 * 10; y += r2 * size; break;
    case 7: { const double l = r1 * size; x += std::cos(ang) * l; y += std::sin(ang) * l; if (p(20)) { x = cx; y = cy; } break; }
    case 8: x = p(35) ? (p(50) ? 0 : 65535) : rnd() % 65536u; y = p(35) ? (p(50) ? 0 : 65535) : rnd() % 65536u; break;
    default: x += (i & 1) ? size * 0.2 : 0; y += (i & 2) ? size * 0.15 : 0; break;
    }
    v.x = static_cast<float>(c16(x)) / 16.0f;
    v.y = static_cast<float>(c16(y)) / 16.0f;
}
static int g_ver;
static void newClut()
{
    // another version of all palettes in use: random colours, or a smooth ramp, some with many transparent ones
    for (int k = 0; k < 64; ++k)
    {
        const int kind = ri(0, 3);
        for (int i = 0; i < 256; ++i)
        {
            uint32_t c = static_cast<uint32_t>(rnd());
            if (kind == 1) c = static_cast<uint32_t>(i) * 0x00010101u | static_cast<uint32_t>(i) << 24;
            if (kind == 2) c = (c & 0xFFFFFFu) | (i % 16 < 8 ? 0u : static_cast<uint32_t>(ri(0, 255)) << 24);
            if (kind == 3) c = p(50) ? 0xFFFFFFFFu : 0u;
            g_clut[k][i] = static_cast<uint16_t>(c); g_clut[k][i + 256] = static_cast<uint16_t>(c >> 16);
        }
    }
    ++g_ver;
}
static void makeBatch(std::vector<Cmd> &out, int size)
{
    out.clear();
    while (static_cast<int>(out.size()) < size)
    {
        if (out.empty() || p(80)) newState();
        else // the same draw with another palette or TEXA
        {
            g_st.context.tex0.csa = static_cast<uint8_t>(p(60) ? 0 : ri(0, 31));
            if (p(40)) g_st.texa.ta0 = static_cast<uint8_t>(rnd());
        }
        const int clut = p(50) ? ri(0, 7) : ri(0, 63);
        const uint8_t n = static_cast<uint8_t>(pick({1, 2, 8, 8, 8, 32, 32}));
        int shape = ri(0, kShapes - 1); const int prim = ri(3, 5), count = shape == 3 || shape == 8 ? ri(1, 4) : ri(1, 16);
        const auto &sc = g_st.context.scissor;
        double cx = (sc.x0 + rf() * (sc.x1 - sc.x0)) * 16 + g_st.context.xyoffset.ofx, cy = (sc.y0 + rf() * (sc.y1 - sc.y0)) * 16 + g_st.context.xyoffset.ofy;
        if (p(15)) { cx = (p(50) ? sc.x0 : sc.x1) * 16.0 + g_st.context.xyoffset.ofx + ri(-20, 20); cy = (p(50) ? sc.y0 : sc.y1) * 16.0 + g_st.context.xyoffset.ofy + ri(-20, 20); }
        if (g_focus == 'b') shape = p(50) ? 4 : p(50) ? 7 : 8;
        const double ang = rf() * 6.283, len = (100.0 + rf() * 12000.0) * (g_focus == 'b' ? 4.0 : 1.0);
        g_attr = g_focus == 'g' ? ri(2, 5) : p(45) ? 0 : ri(0, 5); g_zmode = ri(0, 3);
        g_st.prim.type = static_cast<GSPrimType>(prim);
        GSVertex q[3]{};
        const bool newRun = out.empty() || p(30);
        for (int i = 0, made = 0; made < count; ++i)
        {
            GSVertex v{};
            position(shape, i, cx, cy, ang, len, v);
            attributes(v);
            if (i < 3) q[i] = v;
            else if (prim == GS_PRIM_TRIANGLE) q[i % 3] = v;
            else if (prim == GS_PRIM_TRISTRIP) { q[0] = q[1]; q[1] = q[2]; q[2] = v; }
            else { q[1] = q[2]; q[2] = v; }
            if (i < 2 || (prim == GS_PRIM_TRIANGLE && i % 3 != 2)) continue;
            Cmd c{};
            c.b.vertices = {q[0], q[1], q[2]}; c.b.vertexCount = 3; c.b.state = g_st;
            c.clut = clut; c.n = n; c.newRun = made == 0 && newRun; c.shape = static_cast<uint8_t>(shape); c.tex = static_cast<uint8_t>(g_texKind);
            out.push_back(c);
            ++made;
            if (p(10)) cx += 160;
        }
    }
}
static void describe(const Cmd &c)
{
    const auto &s = c.b.state; const auto &x = s.context;
    printf("  shape=%s tex=%s n=%u clut=%d fbp=%u fbw=%u fpsm=%u fbmsk=%x zbp=%u zpsm=%u zmsk=%d sc=%u-%u,%u-%u of=%u,%u test=%llx alpha=%llx\n", kShape[c.shape], kTexName[c.tex], c.n, c.clut, x.frame.fbp, x.frame.fbw, x.frame.psm,
           x.frame.fbmsk, x.zbuf.zbp, x.zbuf.psm, x.zbuf.zmask, x.scissor.x0, x.scissor.x1, x.scissor.y0, x.scissor.y1, x.xyoffset.ofx, x.xyoffset.ofy, x.test, x.alpha);
    printf("  tbp=%u tbw=%u psm=%u %ux%u tcc=%u tfx=%u cpsm=%u csa=%u clamp=%llx linear=%d fst=%d iip=%d abe=%d fge=%d pabe=%d\n", x.tex0.tbp0, x.tex0.tbw, x.tex0.psm, s.textureWidth, s.textureHeight, x.tex0.tcc, x.tex0.tfx, x.tex0.cpsm,
           x.tex0.csa, x.clamp, s.linearFilter, s.prim.fst, s.prim.iip, s.prim.abe, s.prim.fge, s.pabe);
    for (const auto &v : c.b.vertices)
        printf("  v %.4f %.4f z=%.0f rgba=%u,%u,%u,%u s=%.9g t=%.9g q=%.9g u=%u v=%u fog=%u\n", v.x, v.y, v.z, v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.u, v.v, v.fog);
}

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    if (const char *f = getenv("FOCUS")) g_focus = f[0];
    const uint64_t seed0 = strtoull(argv[3], nullptr, 10);
    const double seconds = atof(argv[4]);
    const bool scalar = argc > 5 && !strcmp(argv[5], "scalar");
    const int serial = 0;
    if (scalar) _putenv_s("PS2X_GS_SIMD_TRI", "0"); // read when a backend is loaded
    Lib a = load(argv[1]);
    if (scalar) _putenv_s("PS2X_GS_SIMD_TRI", "1");
    Lib b = load(argv[2]);
    uint8_t *const start = (uint8_t *)_aligned_malloc(kVram, 4096), *const noise = (uint8_t *)_aligned_malloc(kVram, 4096);
    std::vector<Cmd> cmds;
    uint64_t draws = 0, batches = 0, changed = 0, bad = 0, byShape[kShapes] = {}, byTex[8] = {}, byN[33] = {}, pxShape[kShapes] = {}, badShape[kShapes] = {}, run = 0, byPrim[7] = {}, touched = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    g_s = seed0 * 7919u;
    for (size_t i = 0; i < kVram; i += 8) { uint64_t r = rnd(); memcpy(noise + i, &r, 8); }
    for (uint64_t k = 0; secs() < seconds; ++k)
    {
        g_s = seed0 * 1000003u + k;
        // fresh memory for every batch; every other one with small depths, so that depth tests pass often
        memcpy(a.vram, noise, kVram);
        if (k & 1)
            for (size_t i = 0; i < kVram; i += 4) a.vram[i + 3] &= 0x3F;
        memcpy(b.vram, a.vram, kVram); memcpy(start, a.vram, kVram);
        newClut();
        makeBatch(cmds, 60);
        // one kind of shape per batch every third time, to count pixels by shape
        const uint64_t run0 = run;
        auto play = [&](Lib &l, const Cmd &c, uint64_t r, int ser) { if (c.newRun) l.run(r); l.draw(&c.b, c.n, g_clut[c.clut], ser); };
        for (auto &c : cmds) { if (c.newRun) ++run; play(a, c, run, serial); }
        run = run0;
        for (auto &c : cmds) { if (c.newRun) ++run; play(b, c, run, 0); }
        ++batches;
        for (auto &c : cmds) { ++draws; ++byShape[c.shape]; ++byTex[c.tex]; ++byN[c.n]; ++byPrim[c.b.state.prim.type]; }
        const uint32_t *const wa = (const uint32_t *)a.vram, *const ws = (const uint32_t *)start;
        for (size_t i = 0; i < kVram / 4; ++i) changed += wa[i] != ws[i];
        if (memcmp(a.vram, b.vram, kVram) == 0) continue;
        ++bad;
        if (bad > 200) break;
        // find the first draw that differs
        memcpy(a.vram, start, kVram); memcpy(b.vram, start, kVram);
        run += 1000;
        for (size_t i = 0; i < cmds.size(); ++i)
        {
            auto &c = cmds[i];
            if (c.newRun) ++run;
            play(a, c, run, serial); play(b, c, run, 0);
            if (memcmp(a.vram, b.vram, kVram) == 0) continue;
            ++badShape[c.shape];
            if (bad <= 6)
            {
                const uint32_t *const x = (const uint32_t *)a.vram, *const y = (const uint32_t *)b.vram;
                size_t n = 0, first = 0;
                for (size_t j = 0; j < kVram / 4; ++j) if (x[j] != y[j]) { if (!n) first = j; ++n; }
                printf("DIFFERENT batch %llu draw %zu: %zu words, first at word %zu (page %zu): %08x / %08x\n", k, i, n, first, first / 2048, x[first], y[first]);
                describe(c);
                // alone, in a fresh run
                memcpy(a.vram, start, kVram); memcpy(b.vram, start, kVram);
                ++run; a.run(run); b.run(run);
                a.draw(&c.b, c.n, g_clut[c.clut], serial); b.draw(&c.b, c.n, g_clut[c.clut], 0);
                printf("  alone: %s\n", memcmp(a.vram, b.vram, kVram) ? "different too" : "same");
            }
            break;
        }
        run += 1000;
    }
    printf("seed %llu: %llu batches, %llu triangles, %llu changed words, each time 4 MB compared; %llu batches different\n", seed0, batches, draws, changed, bad);
    printf(" shapes:"); for (int i = 0; i < kShapes; ++i) printf(" %s %llu%s", kShape[i], byShape[i], i + 1 < kShapes ? "," : "\n");
    printf(" textures:"); for (int i = 0; i < 8; ++i) printf(" %s %llu%s", kTexName[i], byTex[i], i < 7 ? "," : "\n");
    printf(" list %llu, strip %llu, fan %llu; rows shared by 1: %llu, 2: %llu, 8: %llu, 32: %llu\n", byPrim[3], byPrim[4], byPrim[5], byN[1], byN[2], byN[8], byN[32]);
    if (bad) { printf(" first differing draws:"); for (int i = 0; i < kShapes; ++i) printf(" %s %llu,", kShape[i], badShape[i]); printf("\n"); }
    for (Lib *l : {&a, &b})
        if (l->cnt)
        {
            const uint64_t *c = l->cnt;
            printf(" 8-wide strips of triangles: tight %llu, old bounds %llu (refused by the error bound %llu), float palette %llu, glow rows %llu (tight %llu)\n", c[0], c[1], c[2], c[3], c[4], c[5]);
            printf(" tight rows %llu, of those empty %llu, pixels kept %llu, pixels left out and checked one by one %llu, of those covered %llu, nearest weight %.9f (limit -0.0001)\n", c[6], c[7], c[8], c[9], c[10], l->mx[0]);
            printf(" float palette groups %llu, glow pixels %llu\n", c[11], c[12]);
            for (int i = 0; i < 8; ++i) printf(" %s: strips nearest %llu / bilinear %llu, pixels %llu / %llu\n", kTexName[i], c[16 + i * 2], c[17 + i * 2], c[32 + i * 2], c[33 + i * 2]);
        }
    return bad ? 1 : 0;
}
