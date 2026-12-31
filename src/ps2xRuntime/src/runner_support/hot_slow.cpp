// hot_slow.cpp: memory accesses of hotgen.py's functions outside plain RAM.
#include "hot.h"
namespace
{
    struct Slot // ctx->pc and the delay slot marks as the recompiled code leaves them at this instruction
    {
        R5900Context *c; bool on;
        Slot(R5900Context *ctx, uint32_t at) : c(ctx), on((at & 1u) != 0u)
        {
            c->pc = at & ~1u;
            if (on) { c->in_delay_slot = true; c->branch_pc = (at & ~1u) - 4u; }
        }
        ~Slot() { if (on) c->in_delay_slot = false; }
    };
}
#define R(bits, T) __declspec(noinline) T hotRead##bits(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t a, uint32_t at) { Slot s(ctx, at); return READ##bits(a); }
#define W(bits, T) __declspec(noinline) void hotWrite##bits(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t a, T v, uint32_t at) { Slot s(ctx, at); WRITE##bits(a, v); }
R(8, uint8_t) R(16, uint16_t) R(32, uint32_t) R(64, uint64_t)
W(8, uint8_t) W(16, uint16_t) W(32, uint32_t) W(64, uint64_t)
__declspec(noinline) __m128i __vectorcall hotRead128(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t a, uint32_t at) { Slot s(ctx, at); return READ128(a); }
__declspec(noinline) void __vectorcall hotWrite128(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t a, __m128i v, uint32_t at) { Slot s(ctx, at); WRITE128(a, v); }
