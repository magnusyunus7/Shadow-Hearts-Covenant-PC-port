// Replays VFY1 records written by PS2X_VU1_AOT_VERIFY (inputs of VU1 runs whose
// translated result differed from the interpreter's) through the same verified path.
// usage: vfy_replay.exe <records.bin> [index]
#include "gen_open.h"
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

struct Record
{
    uint32_t startPc, top, itop, maxCycles;
    uint64_t cycle;
    VU1State state;
    std::vector<uint8_t> code, data;
};

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<Record> records;
    uint32_t header[6];
    while (file.read(reinterpret_cast<char *>(header), sizeof(header)))
    {
        if (header[0] != 0x31594656u || header[5] != sizeof(VU1State))
        {
            std::fprintf(stderr, "bad record\n");
            return 1;
        }
        Record r;
        r.startPc = header[1];
        r.top = header[2];
        r.itop = header[3];
        r.maxCycles = header[4];
        file.read(reinterpret_cast<char *>(&r.cycle), sizeof(r.cycle));
        file.read(reinterpret_cast<char *>(&r.state), sizeof(r.state));
        r.code.resize(PS2_VU1_CODE_SIZE);
        r.data.resize(PS2_VU1_DATA_SIZE);
        file.read(reinterpret_cast<char *>(r.code.data()), r.code.size());
        file.read(reinterpret_cast<char *>(r.data.data()), r.data.size());
        if (!file)
            return 3;
        records.push_back(std::move(r));
    }
    std::fprintf(stderr, "%zu records\n", records.size());
    PS2Memory mem;
    if (!mem.initialize())
        return 4;
    GS gs;
    gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs());
    mem.setGifPacketCallback([](const uint8_t *, uint32_t) {});
    VU1Interpreter vu;
    const int only = argc > 2 ? std::atoi(argv[2]) : -1;
    for (size_t i = 0; i < records.size(); ++i)
    {
        if (only >= 0 && static_cast<size_t>(only) != i)
            continue;
        const Record &r = records[i];
        std::memcpy(mem.getVU1Code(), r.code.data(), r.code.size());
        mem.markVU1CodeModified();
        std::memcpy(mem.getVU1Data(), r.data.data(), r.data.size());
        vu.m_state = r.state;
        vu.m_cycle = r.cycle;
        std::fprintf(stderr, "record %zu: entry %04x budget %u cycle %llu\n", i, r.startPc, r.maxCycles,
                     static_cast<unsigned long long>(r.cycle));
        vu.execute(mem.getVU1Code(), PS2_VU1_CODE_SIZE, mem.getVU1Data(), PS2_VU1_DATA_SIZE, gs, &mem,
                   r.startPc, r.top, r.itop, r.maxCycles);
    }
    std::fflush(nullptr);
    std::_Exit(0);
}
