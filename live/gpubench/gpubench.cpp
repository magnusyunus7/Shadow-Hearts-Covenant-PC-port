// gpubench: times the game's GPU sprite path (vulkan-prototype/batched/gpu_replay.cpp, included
// as is) on synthetic sprites, to split the GS thread's ~2.4 ms wait per GPU sprite submission
// into a fixed submit/fence cost and a per-pixel cost. No game data. Built in the work folder
// (build_gpubench.cmd; the included file is the same as live/vulkan/gpu_replay.cpp, and it needs
// the prototype's embedded_sprite.h, gpu_game.h, Vulkan headers and vk_loader.lib).
#include "../vulkan-prototype/batched/gpu_replay.cpp"
#include <cstdio>
#include <cstdlib>
#include <chrono>

static double timeIt(int reps, const std::vector<SpriteDraw> &batch)
{
    const double before = gpuDispatchSeconds();
    for (int i = 0; i < reps; ++i)
        submitGpuSprites(batch);
    return (gpuDispatchSeconds() - before) / reps * 1e3; // ms per submission
}

int main()
{
    _putenv_s("PS2X_GS_VULKAN", "amd");
    if (!acquireExperimentalVram())
        return 1;
    auto make = [](uint32_t w, uint32_t h, bool blend, bool textured, bool bilinear)
    {
        SpriteDraw d{};
        auto &p = d.params;
        p.width = w; p.height = h; p.pitch = 8; p.framePage = 0; p.depthPage = 64;
        p.rgba = 0x80406080u; p.flags = 1u | (blend ? 4u : 0u); p.depthTest = 1;
        p.alphaMode = 0x44u; // (Cs - Cd) * As + Cd
        if (textured)
        {
            p.textureMode = 1u | (bilinear ? 2u : 0u) | 16u | (1u << 5); // TCC, DECAL
            p.textureBlock = 128u * 32u; p.texturePitch = 8;
            d.u.resize(w); d.v.resize(h);
            for (uint32_t x = 0; x < w; ++x) d.u[x] = {x, x + 1u, 0.5f};
            for (uint32_t y = 0; y < h; ++y) d.v[y] = {y, y + 1u, 0.5f};
        }
        return d;
    };
    struct Case { const char *name; uint32_t w, h; bool blend, tex, bil; int per, reps; };
    const Case cases[] = {
        {"1x1 fill", 1, 1, false, false, false, 1, 2000},
        {"64x64 fill", 64, 64, false, false, false, 1, 1000},
        {"512x448 fill", 512, 448, false, false, false, 1, 300},
        {"512x448 blend", 512, 448, true, false, false, 1, 300},
        {"512x448 tex point", 512, 448, false, true, false, 1, 300},
        {"512x448 tex bilinear blend", 512, 448, true, true, true, 1, 300},
        {"2 x 512x448 blend per submit", 512, 448, true, false, false, 2, 200},
        {"1x1 fill (again)", 1, 1, false, false, false, 1, 2000},
    };
    for (const Case &c : cases)
    {
        std::vector<SpriteDraw> batch(c.per, make(c.w, c.h, c.blend, c.tex, c.bil));
        timeIt(20, batch); // warm up
        const double ms = timeIt(c.reps, batch);
        const double px = double(c.w) * c.h * c.per;
        std::printf("%-32s %8.3f ms/submit  %8.1f Mpx/s\n", c.name, ms, px / (ms * 1e3));
    }
    stopGpuReplay();
    return 0;
}
