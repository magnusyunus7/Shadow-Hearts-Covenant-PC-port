# patch_pres.py: claude-ringskip's GS_CPU_BACKEND.cpp and claude-ownsplit's GS_FRONTEND.cpp -> this folder's.
# The window thread turned video memory into the shown picture one pixel at a time through a function table, after a
# second 4 MB copy of it. Now: whole rows, and no second copy when the frontend already holds a private one.
# PS2X_GS_PRESENT_FAST=0 = as before.
from pathlib import Path
here = Path(__file__).resolve().parent
def patch(src, name, reps):
    t = (here.parent / src / name).read_bytes().decode('utf-8'); nl = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for a, b in reps:
        assert t.count(a) == 1, (t.count(a), a[:90])
        t = t.replace(a, b)
    (here / name).write_bytes(t.replace('\n', nl).encode('utf-8'))
patch('claude-ringskip', 'GS_CPU_BACKEND.cpp', [
('''bool GSCpuBackend::CopyFrameToHostRgba(const GSFrameReg &frame,
''', '''// claude-presfast
static bool presentFast()
{
    static const bool on = []
    {
        const char *v = std::getenv("PS2X_GS_PRESENT_FAST");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-present] shown picture read %s\\n", enabled ? "by rows, from the snapshot itself" : "pixel by pixel from a second copy (PS2X_GS_PRESENT_FAST=0)");
        return enabled;
    }();
    return on;
}
static thread_local bool t_presentInPlace = false;
// The caller's backend reads memory that nothing writes meanwhile: Present() needs no copy of it.
void ps2x_gsPresentInPlace(bool on)
{
    t_presentInPlace = on;
}

bool GSCpuBackend::CopyFrameToHostRgba(const GSFrameReg &frame,
'''),
('''    const uint32_t stride = fbw * 64u * bytesPerPixel;

    for (uint32_t y = 0; y < height; ++y)
    {
''', '''    const uint32_t stride = fbw * 64u * bytesPerPixel;

    if (useLocalMemoryLayout && (frame.psm == GS_PSM_CT32 || frame.psm == GS_PSM_CT24) && presentFast())
    {
        const uint32_t opaque = preserveAlpha && frame.psm != GS_PSM_CT24 ? 0u : 0xFF000000u;
        for (uint32_t y = 0; y < height; ++y)
        {
            uint8_t *dst = outPixels.data() + y * kHostFrameWidth * 4u;
            const fastras::Row32 row = fastras::row32(fastras::g_pageC32, basePtr, fbw, sourceOriginY + y);
            for (uint32_t x = 0; x < width; ++x)
            {
                const uint32_t color = fastras::load32(m_vram + row.byteAddr(sourceOriginX + x)) | opaque;
                std::memcpy(dst + x * 4u, &color, 4u);
            }
        }
        return true;
    }

    for (uint32_t y = 0; y < height; ++y)
    {
'''),
('''    thread_local std::vector<uint8_t> snapshot;
    GSPresentationRequest consistent = request;
''', '''    if (t_presentInPlace && !request.refreshUnderLock && m_vram && m_vramSize != 0u && presentFast())
        return PresentFromLocalMemory(request);
    thread_local std::vector<uint8_t> snapshot;
    GSPresentationRequest consistent = request;
'''),
])
patch('claude-ownsplit', 'GS_FRONTEND.cpp', [
('''                    PresentationFrame frame;
                    try
                    {
                        frame = m_slots[slot].present.Present(marked);
                    }
                    catch (...)
                    {
''', '''                    PresentationFrame frame;
                    ps2x_gsPresentInPlace(true); // claude-presfast: nobody writes a slot with readers
                    try
                    {
                        frame = m_slots[slot].present.Present(marked);
                        ps2x_gsPresentInPlace(false);
                    }
                    catch (...)
                    {
                        ps2x_gsPresentInPlace(false);
'''),
])
t = (here / 'GS_FRONTEND.cpp').read_bytes().decode('utf-8'); i = t.index('#include')
(here / 'GS_FRONTEND.cpp').write_bytes((t[:i] + 'void ps2x_gsPresentInPlace(bool on); // claude-presfast, GS_CPU_BACKEND.cpp\n' + t[i:]).encode('utf-8'))
