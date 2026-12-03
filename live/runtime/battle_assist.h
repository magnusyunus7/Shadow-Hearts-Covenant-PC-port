#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

    inline bool enabled()
    {
        static const bool enabled = [] {
            const char *setting = std::getenv("PS2X_SHC_BATTLE_ASSIST");
            return setting && std::strcmp(setting, "1") == 0;
        }();
        return enabled;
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

    inline bool isPartyActor(const uint8_t *ram, uint32_t actor)
    {
        return (ram[actor + 0xb0] & 3) == 3 &&
               (ram[actor + 0xb4] & 1) == 0 &&
               read<int32_t>(ram, actor + 0x12c) > 0;
    }

    template <typename T>
    T protect(const uint8_t *ram, uint32_t actor, uint32_t maximumOffset, T original)
    {
        if (!enabled())
            return original;

        const uint32_t base = activeBattle(ram);
        const uint32_t offset = actor - base;
        if (!base || offset >= kActorCount * kActorStride ||
            offset % kActorStride != 0 || !isPartyActor(ram, actor))
            return original;

        return read<T>(ram, actor + maximumOffset);
    }

    inline void refill(uint8_t *ram)
    {
        const uint32_t base = activeBattle(ram);
        if (!base)
            return;

        for (uint32_t i = 0; i < kActorCount; ++i)
        {
            const uint32_t actor = base + i * kActorStride;
            if (!isPartyActor(ram, actor))
                continue;

            store(ram, actor + 0x130, read<uint32_t>(ram, actor + 0x12c));
            store(ram, actor + 0x136, read<uint16_t>(ram, actor + 0x134));
            store(ram, actor + 0x13a, read<uint16_t>(ram, actor + 0x138));

            static const bool logged = [] {
                std::fputs("[battle-assist] party HP, MP and SP refill active\n", stderr);
                return true;
            }();
            (void)logged;
        }
    }
}
