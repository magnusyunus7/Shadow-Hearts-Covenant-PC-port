// gsrec.h: the file PS2X_GS_RECORD writes, for the recorder (recorder.py puts it into gs_frontend.cpp) and for recplay.cpp.
// Head, then <stateBytes> bytes of GS (m_ctx .. m_vtxIndex, as they lie in memory), the video memory, then records: Rec + payload. No padding between them.
#pragma once
#include <cstdint>
namespace gsrec
{
    enum Kind : uint8_t { Gif = 1, GifPacked, Vsync, Reg, Image, Clear, ClearActive, Write, Read, Consume, End = 255 };
    struct Head
    {
        char magic[8]; // "GSREC1\0\0"
        uint32_t headBytes, stateBytes, vramBytes, gsBytes; // gsBytes = sizeof(GS)
        uint32_t cbp[2];
        uint16_t clut[512];
    };
    struct Rec
    {
        uint32_t magic; // kRec
        uint8_t kind, reg;
        uint16_t zero;
        uint32_t size, more; // payload bytes; End: 0 = complete, the payload is the video memory; 1 = stopped, the disk was too slow; 2 = could not be written
        int64_t ns;          // since the state was taken
    };
    constexpr uint32_t kRec = 0x31434552u;
    static_assert(sizeof(Rec) == 24u && sizeof(Head) == 1056u);
}
