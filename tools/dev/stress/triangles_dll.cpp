// One backend as a DLL: the test loads several of them side by side.
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/ps2_gs_memory.h"
#include <memory>
void ps2x_gsSetDrawRun(uint64_t run);
static std::unique_ptr<GSCpuBackend> g_b;
static GSMem::TexturePageCache g_c[32];
extern "C" __declspec(dllexport) void fzInit(uint8_t *vram) { g_b = std::make_unique<GSCpuBackend>(); g_b->Initialize(vram, 4u << 20); }
extern "C" __declspec(dllexport) void fzRun(uint64_t run) { ps2x_gsSetDrawRun(run); for (auto &c : g_c) c.Invalidate(); }
// serial: as the GS thread alone draws (page cache, scalar loops)
extern "C" __declspec(dllexport) void fzDraw(const GSPrimitiveBatch *b, uint32_t n, const uint16_t *clut, int serial)
{
    if (serial) { g_b->TextureFlush(); g_b->DrawRowsUnlocked(*b, 0, 1, nullptr, clut); return; }
    for (uint32_t i = 0; i < n; ++i) g_b->DrawRowsUnlocked(*b, i, n, &g_c[i], clut);
}
