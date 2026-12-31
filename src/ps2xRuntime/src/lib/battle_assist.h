#pragma once

#include <cstdint>
#include <cstring>

// Reads the state of a battle from the memory of the game.
namespace shc_battle_assist
{
    constexpr uint32_t kBattleOverlay = 0x45ea80;
    constexpr uint32_t kBattleActorPointer = 0x440000;
    constexpr uint32_t kActorStride = 0x510;
    constexpr uint32_t kActorCount = 12;
    constexpr uint32_t kRamSize = 0x02000000;

    template <typename T>
    T read(const uint8_t *ram, uint32_t address)
    {
        T value;
        std::memcpy(&value, ram + address, sizeof(value));
        return value;
    }

    template <typename T>
    void store(uint8_t *ram, uint32_t address, T value)
    {
        std::memcpy(ram + address, &value, sizeof(value));
    }

    inline uint32_t activeBattle(const uint8_t *ram)
    {
        if (read<uint32_t>(ram, kBattleOverlay) != 0x336f574d ||
            read<uint32_t>(ram, kBattleOverlay + 4) != 2)
            return 0;

        const uint32_t base = read<uint32_t>(ram, kBattleActorPointer);
        if ((base & 15) != 0 || base < 0x6e8480 ||
            base > kRamSize - kActorCount * kActorStride)
            return 0;

        return base;
    }
}
