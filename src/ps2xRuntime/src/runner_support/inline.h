// claude-inline: forced in after the precompiled header and nolog.h when compiling the recompiled game
// code. In the very large generated functions MSVC stops inlining the small register and memory helpers
// of ps2_runtime_macros.h, so every SET_GPR_*, GPR_* 64-bit read and FAST_READ/WRITE paid a call (and
// passed __m128i values through memory): Ps2SetGprLow64 alone was 2% of the game thread.
//
// Each register helper below has the same body as in ps2_runtime_macros.h, marked __forceinline, and
// the macros that name the helper now reach the copy here. At every call site the register number and
// lane are constants, so the copies fold to a move or two.
//
// The memory helpers (Ps2FastRead/Write*_fi, with their rare wrap-around path past the end of the
// 32 MB RAM left as a call to the original) are defined but not switched on: forcing them inline adds
// an address branch at every access, and in the largest generated functions that ran the compiler out
// of heap (C1002) on this 7.4 GB machine. Their profile samples were mostly the memory access itself.
#pragma once
#include "ps2_runtime_macros.h"

static __forceinline int32_t Ps2ExtractEpi32_fi(__m128i v, int index)
{
    switch (index & 3)
    {
    case 0:
        return _mm_extract_epi32(v, 0);
    case 1:
        return _mm_extract_epi32(v, 1);
    case 2:
        return _mm_extract_epi32(v, 2);
    default:
        return _mm_extract_epi32(v, 3);
    }
}

static __forceinline int64_t Ps2ExtractEpi64_fi(__m128i v, int index)
{
    if ((index & 1) == 0)
    {
        return _mm_cvtsi128_si64(v);
    }
    else
    {
        return _mm_extract_epi64(v, 1);
    }
}

static __forceinline void Ps2SetGprLow64_fi(R5900Context *ctx, int reg, __m128i new_low)
{
    if (reg != 0)
    {
        ctx->r[reg] = _mm_castpd_si128(_mm_move_sd(_mm_castsi128_pd(ctx->r[reg]), _mm_castsi128_pd(new_low)));
    }
}

static __forceinline uint32_t Ps2FastRead32_fi(const uint8_t *rdram, uint32_t addr)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(uint32_t)))
        return Ps2FastRead32(rdram, addr);
    uint32_t value;
    std::memcpy(&value, rdram + offset, sizeof(value));
    return value;
}

static __forceinline uint64_t Ps2FastRead64_fi(const uint8_t *rdram, uint32_t addr)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(uint64_t)))
        return Ps2FastRead64(rdram, addr);
    uint64_t value;
    std::memcpy(&value, rdram + offset, sizeof(value));
    return value;
}

static __forceinline __m128i Ps2FastRead128_fi(const uint8_t *rdram, uint32_t addr)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(__m128i)))
        return Ps2FastRead128(rdram, addr);
    __m128i value;
    std::memcpy(&value, rdram + offset, sizeof(value));
    return value;
}

static __forceinline void Ps2FastWrite32_fi(uint8_t *rdram, uint32_t addr, uint32_t value)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(uint32_t)))
    {
        Ps2FastWrite32(rdram, addr, value);
        return;
    }
    std::memcpy(rdram + offset, &value, sizeof(value));
}

static __forceinline void Ps2FastWrite64_fi(uint8_t *rdram, uint32_t addr, uint64_t value)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(uint64_t)))
    {
        Ps2FastWrite64(rdram, addr, value);
        return;
    }
    std::memcpy(rdram + offset, &value, sizeof(value));
}

static __forceinline void Ps2FastWrite128_fi(uint8_t *rdram, uint32_t addr, __m128i value)
{
    const uint32_t offset = addr & PS2_RAM_MASK;
    if (!Ps2FastRangeIsContiguous(offset, sizeof(__m128i)))
    {
        Ps2FastWrite128(rdram, addr, value);
        return;
    }
    std::memcpy(rdram + offset, &value, sizeof(value));
}

#ifndef CLAUDE_INLINE_TEST // inline_test.cpp calls both versions by name
#define Ps2ExtractEpi32 Ps2ExtractEpi32_fi
#define Ps2ExtractEpi64 Ps2ExtractEpi64_fi
#define Ps2SetGprLow64 Ps2SetGprLow64_fi
#endif
