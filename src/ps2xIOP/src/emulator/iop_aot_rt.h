// claude-iopaot: what the translated sound driver code (iop_gen.py's output) is written with. Same memory
// rules as iopfast2::runPlain (iop_run2.h).
#pragma once
#include <climits>
#include <cstdint>
#include <cstring>
#include "iop_aot.h"

namespace iopaot
{
    __forceinline uint64_t LD64(const uint8_t *p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
    __forceinline uint32_t LD32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
    __forceinline uint32_t LD16(const uint8_t *p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
    template <bool Log>
    __forceinline void undo(Ctx &c, uint32_t phys)
    {
        if constexpr (Log)
        {
            iopfast2::UndoEntry &u = c.undo[(*c.undoCount)++];
            u.phys = phys & ~3u;
            std::memcpy(u.ram, c.ram + u.phys, 4);
            std::memcpy(u.owned, c.owned + u.phys, 4);
        }
    }
    template <bool Log>
    __forceinline void ST8(Ctx &c, uint32_t p, uint32_t v)
    {
        undo<Log>(c, p);
        c.ram[p] = static_cast<uint8_t>(v);
        c.owned[p] = 1u;
    }
    template <bool Log>
    __forceinline void ST16(Ctx &c, uint32_t p, uint32_t v)
    {
        undo<Log>(c, p);
        const uint16_t h = static_cast<uint16_t>(v), one = 0x0101u;
        std::memcpy(c.ram + p, &h, 2);
        std::memcpy(c.owned + p, &one, 2);
    }
    template <bool Log>
    __forceinline void ST32(Ctx &c, uint32_t p, uint32_t v)
    {
        undo<Log>(c, p);
        const uint32_t one = 0x01010101u;
        std::memcpy(c.ram + p, &v, 4);
        std::memcpy(c.owned + p, &one, 4);
    }
    template <bool Log>
    inline void SWL(Ctx &c, uint32_t p, uint32_t value, uint32_t address)
    {
        const uint32_t a = p & ~3u, old = LD32(c.ram + a);
        uint32_t r = value;
        switch (address & 3u)
        {
        case 0u: r = (old & 0xFFFFFF00u) | (value >> 24u); break;
        case 1u: r = (old & 0xFFFF0000u) | (value >> 16u); break;
        case 2u: r = (old & 0xFF000000u) | (value >> 8u); break;
        default: break;
        }
        ST32<Log>(c, a, r);
    }
    template <bool Log>
    inline void SWR(Ctx &c, uint32_t p, uint32_t value, uint32_t address)
    {
        const uint32_t a = p & ~3u, old = LD32(c.ram + a);
        uint32_t r = value;
        switch (address & 3u)
        {
        case 1u: r = (old & 0x000000FFu) | (value << 8u); break;
        case 2u: r = (old & 0x0000FFFFu) | (value << 16u); break;
        case 3u: r = (old & 0x00FFFFFFu) | (value << 24u); break;
        default: break;
        }
        ST32<Log>(c, a, r);
    }
    inline uint32_t LWL(uint32_t reg, uint32_t memory, uint32_t address)
    {
        static constexpr uint32_t masks[4] = {0x00FFFFFFu, 0x0000FFFFu, 0x000000FFu, 0x00000000u};
        static constexpr uint32_t shifts[4] = {24u, 16u, 8u, 0u};
        return (reg & masks[address & 3u]) | (memory << shifts[address & 3u]);
    }
    inline uint32_t LWR(uint32_t reg, uint32_t memory, uint32_t address)
    {
        static constexpr uint32_t masks[4] = {0x00000000u, 0xFF000000u, 0xFFFF0000u, 0xFFFFFF00u};
        static constexpr uint32_t shifts[4] = {0u, 8u, 16u, 24u};
        return (reg & masks[address & 3u]) | (memory >> shifts[address & 3u]);
    }
    __forceinline void MULT(uint32_t a, uint32_t b, uint32_t &hi, uint32_t &lo)
    {
        const int64_t r = static_cast<int64_t>(static_cast<int32_t>(a)) * static_cast<int64_t>(static_cast<int32_t>(b));
        lo = static_cast<uint32_t>(r);
        hi = static_cast<uint32_t>(static_cast<uint64_t>(r) >> 32u);
    }
    __forceinline void MULTU(uint32_t a, uint32_t b, uint32_t &hi, uint32_t &lo)
    {
        const uint64_t r = static_cast<uint64_t>(a) * b;
        lo = static_cast<uint32_t>(r);
        hi = static_cast<uint32_t>(r >> 32u);
    }
    inline void DIV(uint32_t a, uint32_t b, uint32_t &hi, uint32_t &lo)
    {
        const int32_t x = static_cast<int32_t>(a), y = static_cast<int32_t>(b);
        if (y == 0) { lo = x >= 0 ? 0xFFFFFFFFu : 1u; hi = a; }
        else if (x == INT32_MIN && y == -1) { lo = a; hi = 0u; }
        else { lo = static_cast<uint32_t>(x / y); hi = static_cast<uint32_t>(x % y); }
    }
    inline void DIVU(uint32_t a, uint32_t b, uint32_t &hi, uint32_t &lo)
    {
        if (b == 0u) { lo = 0xFFFFFFFFu; hi = a; }
        else { lo = a / b; hi = a % b; }
    }
}
