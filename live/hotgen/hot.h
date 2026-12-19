// hot.h: what the functions written by hotgen.py are built on.
#pragma once
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_syscalls.h"
#include "ps2_stubs.h"
#include <bit>
#include <cstring>
struct HotFunction { const char *name, *bank; uint32_t start, end; PS2Runtime::RecompiledFunction before, hot; const uint32_t *entries; uint32_t entryCount, blocks; };
struct HotUnit { const HotFunction *list; uint32_t count; };
#ifdef HOT_COVERAGE
extern uint8_t g_hotCov[65536];
#define HCOV(n) g_hotCov[n] = 1
#else
#define HCOV(n)
#endif
#define HCHECKPOINT() runtime->eeCheckpointDue()
// Addresses outside plain RAM: the macros of ps2_runtime_macros.h, with ctx as they expect it. at = pc, +1 in a delay slot.
uint8_t hotRead8(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t at);
uint16_t hotRead16(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t at);
uint32_t hotRead32(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t at);
uint64_t hotRead64(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t at);
__m128i __vectorcall hotRead128(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t at);
void hotWrite8(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint8_t v, uint32_t at);
void hotWrite16(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint16_t v, uint32_t at);
void hotWrite32(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint32_t v, uint32_t at);
void hotWrite64(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, uint64_t v, uint32_t at);
void __vectorcall hotWrite128(uint8_t *, R5900Context *, PS2Runtime *, uint32_t a, __m128i v, uint32_t at);
#define HOT_RW(bits, T)                                                                                                        \
    static __forceinline T hotR##bits(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t at, uint32_t a)         \
    {                                                                                                                          \
        if (a > PS2_RAM_SIZE - sizeof(T)) [[unlikely]]                                                                         \
            return hotRead##bits(rdram, ctx, runtime, a, at);                                                                  \
        T v;                                                                                                                   \
        std::memcpy(&v, rdram + a, sizeof(T));                                                                                 \
        return v;                                                                                                              \
    }                                                                                                                          \
    static __forceinline void hotW##bits(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t at, uint32_t a, T v) \
    {                                                                                                                          \
        if (a > PS2_RAM_SIZE - sizeof(T)) [[unlikely]]                                                                         \
            hotWrite##bits(rdram, ctx, runtime, a, v, at);                                                                     \
        else                                                                                                                   \
            std::memcpy(rdram + a, &v, sizeof(T));                                                                             \
    }
HOT_RW(8, uint8_t)
HOT_RW(16, uint16_t)
HOT_RW(32, uint32_t)
HOT_RW(64, uint64_t)
HOT_RW(128, __m128i)
#define HREAD8(at, a) hotR8(rdram, ctx, runtime, at, (uint32_t)(a))
#define HREAD16(at, a) hotR16(rdram, ctx, runtime, at, (uint32_t)(a))
#define HREAD32(at, a) hotR32(rdram, ctx, runtime, at, (uint32_t)(a))
#define HREAD64(at, a) hotR64(rdram, ctx, runtime, at, (uint32_t)(a))
#define HREAD128(at, a) hotR128(rdram, ctx, runtime, at, (uint32_t)(a))
#define HWRITE8(at, a, v) hotW8(rdram, ctx, runtime, at, (uint32_t)(a), (uint8_t)(v))
#define HWRITE16(at, a, v) hotW16(rdram, ctx, runtime, at, (uint32_t)(a), (uint16_t)(v))
#define HWRITE32(at, a, v) hotW32(rdram, ctx, runtime, at, (uint32_t)(a), (uint32_t)(v))
#define HWRITE64(at, a, v) hotW64(rdram, ctx, runtime, at, (uint32_t)(a), (uint64_t)(v))
#define HWRITE128(at, a, v) hotW128(rdram, ctx, runtime, at, (uint32_t)(a), (v))
static __forceinline __m128i hotMerge(__m128i old, uint64_t low)
{
    return _mm_castpd_si128(_mm_move_sd(_mm_castsi128_pd(old), _mm_castsi128_pd(_mm_cvtsi64_si128(static_cast<int64_t>(low)))));
}
#define HGET(n) static_cast<uint64_t>(_mm_cvtsi128_si64(ctx->r[n]))
#define HVEC(n) hotMerge(ctx->r[n], G##n)
// Registers a callee saves with 128-bit stores are written whole, so that its read does not stall on an 8-byte store.
#define HLOW(n)                                                             \
    do                                                                      \
    {                                                                       \
        if constexpr (((n) >= 16 && (n) <= 23) || (n) == 30)                \
            ctx->r[n] = hotMerge(ctx->r[n], G##n);                          \
        else                                                                \
            _mm_storel_epi64(&ctx->r[n], _mm_cvtsi64_si128((int64_t)G##n)); \
    } while (0)
