// What the drawing code needs from the rest of the game, for the test programs of this folder.
#pragma once
#include "embedded_sprite.h"
#include "gpu_replay.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

namespace ps2x_prof
{
    void start(void *gameThreadNativeHandle);
}
uint8_t *startGpuReplay(std::span<const uint32_t> spirv, uint32_t vendor); // gpu_replay.cpp
#ifndef WITH_PS2_MEMORY // the thread of the VU1 (ps2_memory.cpp); there is none here
void ps2x_mtvuSync(int) {}
void ps2x_mtvuSetGsWriteRegister(void (*)(void *, unsigned char, unsigned long long), void *) {}
bool ps2x_mtvuDeferVsyncMark(const unsigned long long *const) { return false; }
bool ps2x_mtvuOnWorkerThread() { return false; }
bool ps2x_mtvuDeferGsWriteRegister(unsigned char, unsigned long long) { return false; }
bool ps2x_mtvuActive() { return false; }
#endif

inline uint64_t fnv(const uint8_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// The settings of the launcher that matter here (release/launcher/src/launcher.cpp), unless they are set. Parts of the drawing code
// read them before main() begins, so the program starts itself again with them and gives back the exit code of that one.
inline void launcherSettings()
{
    static const char *const fixed[][2] = {{"PS2X_GS_THREAD", "1"}, {"PS2X_GS_WORKERS", "8"}, {"PS2X_GS_QUEUE", "512"},
                                           {"PS2X_GS_SMALL_RUN_PIXELS", "2048"}, {"PS2X_GS_VULKAN_BATCH", "0"}, {"PS2X_GS_BAND_SHIFT", "4"}};
    bool again = false;
    for (const auto &f : fixed)
        if (!std::getenv(f[0]))
        {
            SetEnvironmentVariableA(f[0], f[1]);
            again = true;
        }
    if (!again)
        return;
    wchar_t name[2048];
    GetModuleFileNameW(nullptr, name, 2048);
    std::wstring line = GetCommandLineW();
    STARTUPINFOW how{sizeof(how)};
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(name, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &how, &p))
        throw std::runtime_error("cannot start itself again");
    WaitForSingleObject(p.hProcess, INFINITE);
    DWORD code = 9;
    GetExitCodeProcess(p.hProcess, &code);
    std::fflush(nullptr);
    std::_Exit(static_cast<int>(code));
}

// "cpu" = null; else the video memory lies in memory of that graphics chip, which draws the large sprites, as in the game.
inline uint8_t *startGpu(const std::string &who)
{
    if (who == "cpu")
        return nullptr;
    const uint32_t vendor = who == "amd" ? 0x1002u : who == "nvidia" ? 0x10DEu : who == "intel" ? 0x8086u : 0u;
    if (!vendor)
        throw std::runtime_error("cpu, amd, nvidia or intel is needed, not " + who);
    return startGpuReplay(embeddedSprite, vendor);
}

// <capture>.gif: header {'GIFP', number, bytes} + packet, again and again
inline std::vector<std::vector<uint8_t>> readPackets(const std::string &path)
{
    std::vector<std::vector<uint8_t>> out;
    std::ifstream gif(path, std::ios::binary);
    uint32_t header[3];
    while (gif.read(reinterpret_cast<char *>(header), sizeof(header)))
    {
        std::vector<uint8_t> p(header[2]);
        if (header[0] != 0x50464947 || !gif.read(reinterpret_cast<char *>(p.data()), p.size()))
            throw std::runtime_error(path + ": not a list of GIF packets");
        out.push_back(std::move(p));
    }
    if (out.empty())
        throw std::runtime_error(path + ": no packets");
    return out;
}
