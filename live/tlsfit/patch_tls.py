"""patch_tls.py: claude-cmdpool\\GS_CPU_BACKEND.cpp -> GS_CPU_BACKEND.cpp here, with one sprite column table per drawing thread.

drawSpriteFast kept its column table (48 KB) in a thread_local inside a template that exists in 60 variants. Windows copies the whole
block of thread_locals, 2.9 MB, for every thread that starts, the graphics driver's threads too: about 175 MB for some 60 threads, nearly
all of it zeros nobody reads. The table is filled before every use, so one per thread is enough, made when a thread first draws such a sprite."""
from pathlib import Path
here = Path(__file__).resolve().parent
s = (here.parent / 'claude-cmdpool' / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
def r(a, b):
    global s
    assert s.count(a) == 1, (s.count(a), a); s = s.replace(a, b)
r('''    struct RingScratch
    {
''', '''    // claude-tlsfit: one column table for all variants of drawSpriteFast, only in threads that draw (see patch_tls.py)
    struct SpriteTap
    {
        int c0, c1;
        float f;
    };
    constexpr int kSpriteTapMax = 4096;
    __declspec(noinline) SpriteTap *spriteTaps()
    {
        static thread_local std::unique_ptr<SpriteTap[]> s;
        if (!s)
            s.reset(new SpriteTap[kSpriteTapMax]);
        return s.get();
    }

    struct RingScratch
    {
''')
r('''                constexpr int kTabMax = 4096;
''', '''                constexpr int kTabMax = kSpriteTapMax;
''')
r('''                    struct Tap
                    {
                        int c0, c1;
                        float f;
                    };
                    const bool lin = sampler.linear;
''', '''                    using Tap = SpriteTap;
                    const bool lin = sampler.linear;
''')
r('thread_local std::array<Tap, kTabMax> colTap;', 'Tap *const colTap = spriteTaps(); // claude-tlsfit')
r('const Tap *ct = colTap.data();', 'const Tap *ct = colTap;')
(here / 'GS_CPU_BACKEND.cpp').write_text(s, encoding='utf-8'); print('patched')
