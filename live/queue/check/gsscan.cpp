// gsscan <file.rec | capture (with capture.gif beside it)>: classifies every draw with the front end's own checks (scan/GS_FRONTEND_scan.cpp). Draws nothing.
#include "gpu_replay.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include "../claude-swrec/gsrec.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
void ps2x_mtvuSync(int) {}
void ps2x_mtvuSetGsWriteRegister(void (*)(void *, unsigned char, unsigned long long), void *) {}
bool ps2x_mtvuDeferVsyncMark(const unsigned long long *const) { return false; }
bool ps2x_mtvuOnWorkerThread() { return false; }
bool ps2x_mtvuDeferGsWriteRegister(unsigned char, unsigned long long) { return false; }
bool ps2x_mtvuActive() { return false; }
void ps2x_scanReport(const char *name);
bool usingGpuReplay() { return true; } // so that prepareGpuSprite says what it would take; nothing is given to the chip (linked before gpu_replay.obj, /FORCE:MULTIPLE)

static int fail(const char *w) { std::printf("gsscan: %s\n", w); std::fflush(stdout); std::_Exit(3); }
int main(int argc, char **argv)
{
    if (argc < 2) return fail("usage: gsscan <file>");
    const auto preset = [](const char *n, const char *v) { if (!std::getenv(n)) _putenv_s(n, v); };
    preset("PS2X_GS_THREAD", "1"); preset("PS2X_GS_WORKERS", "8"); preset("PS2X_GS_QUEUE", "512"); preset("PS2X_GS_SMALL_RUN_PIXELS", "2048"); preset("PS2X_GS_VULKAN_BATCH", "0"); preset("PS2X_GS_BAND_SHIFT", "4");
    std::cout.setstate(std::ios::failbit);
    const std::string path = argv[1];
    const bool rec = path.size() > 4 && path.substr(path.size() - 4) == ".rec";
    std::vector<uint8_t> vram(PS2_GS_VRAM_SIZE), data;
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return fail("cannot open");
    auto gs = std::make_unique<GS>();
    gs->init(vram.data(), PS2_GS_VRAM_SIZE);
    uint64_t records = 0; bool whole = false;
    if (rec)
    {
        gsrec::Head h; std::vector<uint8_t> state;
        if (std::fread(&h, 1, sizeof(h), f) != sizeof(h) || std::memcmp(h.magic, "GSREC1", 7) != 0 || h.gsBytes != sizeof(GS)) return fail("not a recording of this gs_frontend.h");
        state.resize(h.stateBytes);
        if (std::fread(state.data(), 1, state.size(), f) != state.size() || std::fread(vram.data(), 1, vram.size(), f) != vram.size()) return fail("ends in its first part");
        const GSContext *const ctx = reinterpret_cast<const GSContext *>(reinterpret_cast<const uint8_t *>(&gs->getContextFrame(0)) - offsetof(GSContext, frame));
        std::memcpy(const_cast<GSContext *>(ctx), state.data(), state.size());
        gsrec::Rec r;
        while (std::fread(&r, 1, sizeof(r), f) == sizeof(r) && r.magic == gsrec::kRec)
        {
            if (r.kind == gsrec::End) { whole = r.more == 0u; break; }
            data.resize(std::max<size_t>(r.size, 64u));
            if (std::fread(data.data(), 1, r.size, f) != r.size) break;
            uint64_t q[4]; std::memcpy(q, data.data(), sizeof(q));
            ++records;
            switch (r.kind)
            {
            case gsrec::Gif: gs->processGIFPacket(data.data(), r.size); break;
            case gsrec::GifPacked: (void)gs->processNativePackedGIFPacket(data.data(), r.size); break;
            case gsrec::Reg: gs->writeRegister(r.reg, q[0]); break;
            case gsrec::Image: gs->uploadImageNative(q[0], q[1], q[2], q[3], data.data() + 32, r.size - 32u); break;
            default: break; // marks, reads and writes of single pixels: no draws
            }
        }
    }
    else
    {
        if (std::fread(vram.data(), 1, vram.size(), f) != vram.size()) return fail("short video memory");
        std::fclose(f);
        if (!(f = std::fopen((path + ".gif").c_str(), "rb"))) return fail("no .gif");
        uint32_t h[3];
        while (std::fread(h, 1, sizeof(h), f) == sizeof(h))
        {
            data.resize(std::max<size_t>(h[2], 16u));
            if (h[0] != 0x50464947u || std::fread(data.data(), 1, h[2], f) != h[2]) return fail("bad packet");
            ++records; gs->processGIFPacket(data.data(), h[2]);
        }
        whole = true;
    }
    ps2x_scanReport((path.substr(path.find_last_of("/\\") + 1) + (whole ? "" : " (NOT COMPLETE)")).c_str());
    std::printf("    %llu records read\n", (unsigned long long)records);
    std::fflush(nullptr);
    std::_Exit(0);
}
