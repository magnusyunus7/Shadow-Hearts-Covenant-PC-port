// Hand-written helpers of the functions that changes.py changes. make_game.py copies this file next to the game code.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>

class PS2Runtime;

// The field picture for the "shattering" change to a battle is kept when the game copies it (src: field_snapshot.inc).
namespace shc_shatter
{
    void captureField(PS2Runtime *runtime, uint32_t sourceBlock);
}

namespace shc_changes
{
    // Packets of the blessed light effect: 0x80 bytes per entry, size of the packet at +2. The last entry with a size
    // has to end the GIF packet.
    constexpr uint32_t kEntryBytes = 0x80;
    constexpr uint32_t kPacketSizeOffset = 2;

    template <typename ReadSize>
    uint32_t activeEntryCount(uint32_t count, ReadSize readSize)
    {
        while (count && readSize(count - 1) == 0)
            --count;
        return count;
    }

    // Is a point on a floor triangle? An angle down to -1e-5 rad counts as inside, or a point on the edge between two
    // triangles can be outside of both with the rounding of the PC. PS2X_GY_SEAM=0: exactly 0 as in the game.
    inline float seamLimit()
    {
        static const float limit = []
        {
            const char *v = std::getenv("PS2X_GY_SEAM");
            return (v && v[0] == '0' && v[1] == 0) ? 0.0f : -1.0e-5f;
        }();
        return limit;
    }

    // Processor cycles that one pass of the main loop's wait for the picture change counts. The loop does nothing else,
    // so the time until the next vertical blank passes in fewer rounds. PS2X_SHC_IDLE_SKIP2=0: 32 as everywhere.
    inline uint32_t waitCycles()
    {
        static const uint32_t cycles = []
        {
            const char *v = std::getenv("PS2X_SHC_IDLE_SKIP2");
            uint32_t n = 16384u;
            if (v && *v)
            {
                const unsigned long p = std::strtoul(v, nullptr, 0);
                n = p < 32ul ? 32u : p > (1ul << 20) ? (1u << 20) : static_cast<uint32_t>(p);
            }
            std::fprintf(stderr, "[idle-skip2] flip wait at 0x40a2d0 credits %u EE cycles per pass (PS2X_SHC_IDLE_SKIP2, 0 = old 32)\n", n);
            return n;
        }();
        return cycles;
    }
}
