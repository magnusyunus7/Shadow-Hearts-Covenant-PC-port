#pragma once

#include <cstdint>

namespace shc_effect_packet
{
    constexpr uint32_t kEntryBytes = 0x80;
    constexpr uint32_t kPacketSizeOffset = 2;

    template <typename ReadSize>
    uint32_t activeEntryCount(uint32_t count, ReadSize readSize)
    {
        // The final initialized entry emits the GIF end-of-packet marker.
        while (count && readSize(count - 1) == 0)
            --count;
        return count;
    }
}
