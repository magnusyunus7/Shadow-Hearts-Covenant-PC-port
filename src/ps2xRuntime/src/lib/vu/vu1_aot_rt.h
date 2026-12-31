// VU1 ahead-of-time translation: runtime support shared by the generated
// programs (vu1_aot_programs.cpp) and the VU core (vu_core.cpp).
//
// A translated program is plain C++ produced by aot_gen.exe from microcode
// seen in captures. It reproduces the original queued VU1 model exactly:
// every stall and every commit point (VF/VI/ACC writes, MAC/status/clip flags,
// Q, P, stores) was worked out by the generator, so the code only does the
// arithmetic and the commits, in the right order. What cannot be decided ahead
// of time (the cycle budget, a PATH1 transfer that ends a GIF error, an
// unknown JR target, D/T bits, reserved words) hands the program back to the
// interpreter at that instruction pair, with the pipeline state it expects.
//
// The semantic helpers below are copies of the interpreter code
// (ps2_vu1_upper.cpp, ps2_vu1_lower.cpp, vu_core.cpp normalizeFmacResult /
// calculateFmacProductSticky / updateFmacFlags), rewritten to return results
// instead of queueing them. They are force-inlined with constant instruction
// words, so the compiler drops every switch.
#pragma once

#include "runtime/ps2_vu1.h"
#include "ps2_vu1_detail.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <limits>

#define VU1AOT_INLINE __forceinline
#ifndef VU1AOT_NOINLINE
#define VU1AOT_NOINLINE __declspec(noinline)
#endif

namespace vu1aot
{
    // ------------------------------------------------------------------
    // Interface between generated code and the core
    // ------------------------------------------------------------------
    struct HVf { uint8_t reg, lanes, rel, slot; };   // live pending VF write (latest for its lanes)
    struct HVi { uint8_t reg, rel, slot; };
    struct HAcc { uint8_t lanes, rel, slot; };
    struct HFlag { uint8_t slot, rel, wm, ws, wst, wc; };
    struct HSlot { uint8_t slot, rel; };

    // Pipeline state at the start of an instruction pair (before its stall),
    // relative to Ctx::cycle. Everything due at or before Ctx::cycle has been
    // committed already.
    struct Handoff
    {
        uint32_t pc;
        uint32_t branchTarget;
        uint8_t branchPending, branchDelay, branchDyn; // branchDyn: target in Ctx::dynTarget
        uint8_t ebit;
        uint8_t drain; // latest ready (rel) of any VF/VI/ACC write still in flight
        uint8_t nVf, nVi, nAcc, nFlag, nStore, nEfu;
        uint8_t fdivValid, fdivRel, efuRes;
        uint8_t bkValid, bkReg;
        HVf vf[16];
        HVi vi[8];
        HAcc acc[4];
        HFlag flag[8];
        HSlot store[8];
        HSlot efu[2];
    };

    struct Ctx
    {
        VU1State *st;
        uint8_t *mem; // VU1 data memory (16 KiB)
        uint64_t cycle;
        uint64_t limit;     // min(budget end, cycle of a predicted PATH1 error)
        uint64_t budgetEnd;
        uint32_t workingClip;
        int32_t bk;         // branch-after-IALU backup value
        uint32_t dynTarget; // JR/JALR target when not resolved statically
        bool kickActive;
        uint64_t kickCycle; // last cycle PATH1 has been run to
        alignas(16) float vfv[16][4];
        alignas(16) float accv[4][4];
        int32_t viv[8];
        uint32_t flMac[8], flStatus[8], flSticky[8], flClip[8];
        float fdivVal;
        uint32_t fdivDi;
        float efuVal[2];
        alignas(16) uint32_t stWords[8][4];
        uint32_t stAddr[8];
        uint8_t stMask[8];
        const Handoff *handoff;
        void *vu;
        // PATH1 (XGKICK), implemented by the core:
        void (*kickAdvance)(Ctx &, uint64_t lastCycle); // run transfer cycles up to and including lastCycle
        void (*kickStart)(Ctx &, uint32_t qwordAddress); // XGKICK issued at Ctx::cycle
        uint64_t (*kickPredictEnd)(Ctx &);               // cycle the transfer ends (or fails)
        void (*kickMemoryChanged)(Ctx &);                // re-predict after a store
    };

    using ProgramFn = int (*)(Ctx &); // 0: program ended, 1: hand off (Ctx::handoff)

    struct ProgramWord { uint16_t pairIndex; uint32_t lower, upper; };
    struct Program
    {
        uint32_t entryPc;
        uint32_t wordCount;
        const ProgramWord *words; // every pair the code can execute
        ProgramFn fn;
        uint64_t key;
    };

    // ------------------------------------------------------------------
    // Float helpers (bit-identical copies of the interpreter's)
    // ------------------------------------------------------------------
    VU1AOT_INLINE __m128 norm4(__m128 value)
    {
        const __m128i bits = _mm_castps_si128(value);
        const __m128i exponentMask = _mm_set1_epi32(0x7F800000);
        const __m128i exponent = _mm_and_si128(bits, exponentMask);
        const __m128i zero = _mm_cmpeq_epi32(exponent, _mm_setzero_si128());
        const __m128i saturate = _mm_cmpeq_epi32(exponent, exponentMask);
        const __m128i sign = _mm_andnot_si128(_mm_set1_epi32(0x7FFFFFFF), bits);
        const __m128i keep = _mm_andnot_si128(_mm_or_si128(zero, saturate), bits);
        const __m128i saturated = _mm_and_si128(saturate, _mm_set1_epi32(0x7F7FFFFF));
        return _mm_castsi128_ps(_mm_or_si128(sign, _mm_or_si128(keep, saturated)));
    }

    VU1AOT_INLINE float normOp(float value)
    {
        uint32_t bits = std::bit_cast<uint32_t>(value);
        const uint32_t exponent = (bits >> 23) & 0xFFu;
        if (exponent == 0u)
            bits &= 0x80000000u;
        else if (exponent == 0xFFu)
            bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
        return std::bit_cast<float>(bits);
    }

    VU1AOT_INLINE float normResult(float value)
    {
        uint32_t bits = std::bit_cast<uint32_t>(value);
        const uint32_t sign = bits & 0x80000000u;
        const uint32_t magnitude = bits & 0x7FFFFFFFu;
        const uint32_t exponent = (bits >> 23) & 0xFFu;
        if (magnitude == 0u)
        {
        }
        else if (exponent == 0u)
            bits = sign;
        else if (exponent == 0xFFu)
            bits = sign | 0x7F7FFFFFu;
        return std::bit_cast<float>(bits);
    }

    VU1AOT_INLINE uint8_t normExact(float &value, double exactResult)
    {
        const bool negative = (std::bit_cast<uint64_t>(exactResult) >> 63u) != 0u;
        const double magnitude = std::fabs(exactResult);
        const double maximum = static_cast<double>(std::numeric_limits<float>::max());
        const double minimum = static_cast<double>(std::numeric_limits<float>::min());
        uint8_t flags = negative ? 0x2u : 0u;
        uint32_t bits = negative ? 0x80000000u : 0u;
        if (magnitude == 0.0)
        {
            flags |= 0x1u;
            value = std::bit_cast<float>(bits);
        }
        else if (magnitude > maximum)
        {
            flags |= 0x8u;
            bits |= 0x7F7FFFFFu;
            value = std::bit_cast<float>(bits);
        }
        else if (magnitude < minimum)
        {
            flags |= 0x5u;
            value = std::bit_cast<float>(bits);
        }
        return flags;
    }

    VU1AOT_INLINE __m256d normPd(const float *v)
    {
        const __m128i bits = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v));
        const __m128i sign = _mm_and_si128(bits, _mm_set1_epi32(static_cast<int>(0x80000000u)));
        const __m128i exponent = _mm_and_si128(bits, _mm_set1_epi32(0x7F800000));
        const __m128i isZeroExp = _mm_cmpeq_epi32(exponent, _mm_setzero_si128());
        const __m128i isMaxExp = _mm_cmpeq_epi32(exponent, _mm_set1_epi32(0x7F800000));
        __m128i out = _mm_blendv_epi8(bits, sign, isZeroExp);
        out = _mm_blendv_epi8(out, _mm_or_si128(sign, _mm_set1_epi32(0x7F7FFFFF)), isMaxExp);
        return _mm256_cvtps_pd(_mm_castsi128_ps(out));
    }

    constexpr uint8_t laneBit(uint32_t component) { return static_cast<uint8_t>(1u << (3u - component)); }

    alignas(16) inline constexpr int32_t kLaneMask[16][4] = {
        {0, 0, 0, 0}, {0, 0, 0, -1}, {0, 0, -1, 0}, {0, 0, -1, -1},
        {0, -1, 0, 0}, {0, -1, 0, -1}, {0, -1, -1, 0}, {0, -1, -1, -1},
        {-1, 0, 0, 0}, {-1, 0, 0, -1}, {-1, 0, -1, 0}, {-1, 0, -1, -1},
        {-1, -1, 0, 0}, {-1, -1, 0, -1}, {-1, -1, -1, 0}, {-1, -1, -1, -1}};

    // reg lanes := value lanes (VU lane bits, x = bit 3)
    VU1AOT_INLINE void blend(float *reg, const float *value, uint8_t lanes)
    {
        if (lanes == 0xFu)
        {
            _mm_storeu_ps(reg, _mm_loadu_ps(value));
            return;
        }
        const __m128 mask = _mm_load_ps(reinterpret_cast<const float *>(kLaneMask[lanes & 0xFu]));
        _mm_storeu_ps(reg, _mm_blendv_ps(_mm_loadu_ps(reg), _mm_loadu_ps(value), mask));
    }

    VU1AOT_INLINE int32_t floatToInt(float value, float scale)
    {
        const double scaled = static_cast<double>(value) * static_cast<double>(scale);
        if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max()))
            return std::numeric_limits<int32_t>::max();
        if (scaled <= static_cast<double>(std::numeric_limits<int32_t>::min()))
            return std::numeric_limits<int32_t>::min();
        return static_cast<int32_t>(scaled);
    }

    // ------------------------------------------------------------------
    // Upper FMAC arithmetic with flags (applyFmacDest / applyFmacDestAcc)
    // ------------------------------------------------------------------
    enum Kind : uint8_t { KNone, KAdd, KSub, KMul, KMAdd, KMSub };
    enum Rhs : uint8_t { RBc, RQ, RI, RVt, ROp };

    VU1AOT_INLINE constexpr bool fmacKind(uint32_t upper, Kind &kind, Rhs &rhs)
    {
        const uint32_t opcode = upper & 0x3Fu;
        const uint32_t op = opcode >= 0x3Cu ? (upper & 3u) | ((upper >> 4) & 0x7Cu) : opcode;
        kind = KNone;
        rhs = RVt;
        if (op <= 0x0Fu || (op >= 0x18u && op <= 0x1Bu))
        {
            rhs = RBc;
            kind = op <= 0x03u ? KAdd : op <= 0x07u ? KSub : op <= 0x0Bu ? KMAdd : op <= 0x0Fu ? KMSub : KMul;
            return true;
        }
        switch (op)
        {
        case 0x1Cu: kind = KMul; rhs = RQ; return true;
        case 0x1Eu: kind = KMul; rhs = RI; return true;
        case 0x20u: kind = KAdd; rhs = RQ; return true;
        case 0x21u: kind = KMAdd; rhs = RQ; return true;
        case 0x22u: kind = KAdd; rhs = RI; return true;
        case 0x23u: kind = KMAdd; rhs = RI; return true;
        case 0x24u: kind = KSub; rhs = RQ; return true;
        case 0x25u: kind = KMSub; rhs = RQ; return true;
        case 0x26u: kind = KSub; rhs = RI; return true;
        case 0x27u: kind = KMSub; rhs = RI; return true;
        case 0x28u: kind = KAdd; return true;
        case 0x29u: kind = KMAdd; return true;
        case 0x2Au: kind = KMul; return true;
        case 0x2Cu: kind = KSub; return true;
        case 0x2Du: kind = KMSub; return true;
        case 0x2Eu: kind = opcode >= 0x3Cu ? KMul : KMSub; rhs = ROp; return true;
        default: return false;
        }
    }

    // result: the value for every lane (caller writes the dest lanes).
    // mac/status/sticky: the flag pipeline entry (only when dest != 0).
    // All four lanes at once with SIMD masks; bit-identical to the interpreter's
    // per-lane code (applyFmacDest / normalizeFmacResult / updateFmacFlags).
    constexpr uint8_t kRev4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
    // Component mask (bit k = component k, x = bit 0) -> lane mask vector.
    alignas(16) inline constexpr int32_t kCompMask[16][4] = {
        {0, 0, 0, 0}, {-1, 0, 0, 0}, {0, -1, 0, 0}, {-1, -1, 0, 0},
        {0, 0, -1, 0}, {-1, 0, -1, 0}, {0, -1, -1, 0}, {-1, -1, -1, 0},
        {0, 0, 0, -1}, {-1, 0, 0, -1}, {0, -1, 0, -1}, {-1, -1, 0, -1},
        {0, 0, -1, -1}, {-1, 0, -1, -1}, {0, -1, -1, -1}, {-1, -1, -1, -1}};

    VU1AOT_INLINE __m128 compMask(int m)
    {
        return _mm_load_ps(reinterpret_cast<const float *>(kCompMask[m & 15]));
    }

#ifdef VU1AOT_COUNT
    inline uint64_t g_cnt[8][64];
    struct CntDump { ~CntDump() { const char *n[] = {"fastSingle","fastMadd","slow","zeroSingle"}; for (int k = 0; k < 4; ++k) for (int o = 0; o < 64; ++o) if (g_cnt[k][o]) std::fprintf(stderr, "[cnt] %s op=%02x %llu\n", n[k], o, (unsigned long long)g_cnt[k][o]); } };
    inline CntDump g_cntDump;
    inline uint64_t g_cntTotal;
#define VU1AOT_CNT(k, o) (++g_cnt[k][o], ((++g_cntTotal & 0x3FFFFFu) == 0u ? (g_cntDump.~CntDump(), std::fprintf(stderr, "[cnt] --" "%c", 10)) : 0))
#else
#define VU1AOT_CNT(k, o) ((void)0)
#endif
    VU1AOT_INLINE void fmac(const Ctx &c, uint32_t upper, float *result, uint32_t &mac, uint32_t &status,
                            uint32_t &sticky)
    {
        const VU1State &s = *c.st;
        const uint32_t opcode = upper & 0x3Fu;
        const uint32_t op = opcode >= 0x3Cu ? (upper & 3u) | ((upper >> 4) & 0x7Cu) : opcode;
        const uint8_t dest = DEST(upper);
        const uint8_t fs = FS(upper);
        const uint8_t ft = FT(upper);
        Kind kind = KNone;
        Rhs rhs = RVt;
        fmacKind(upper, kind, rhs);

        // Operands, normalized like the interpreter's (denormal -> 0, Inf/NaN -> max).
        __m128 vs = norm4(_mm_loadu_ps(s.vf[fs]));
        __m128 rv;
        switch (rhs)
        {
        case RBc: rv = _mm_set1_ps(normOp(s.vf[ft][op & 3u])); break;
        case RQ: rv = _mm_set1_ps(normOp(s.q)); break;
        case RI: rv = _mm_set1_ps(normOp(s.i)); break;
        default: rv = norm4(_mm_loadu_ps(s.vf[ft])); break;
        }
        if (rhs == ROp)
        {
            // OPMULA/OPMSUB: x = fs.y*ft.z, y = fs.z*ft.x, z = fs.x*ft.y, w = 0.
            vs = _mm_shuffle_ps(vs, vs, _MM_SHUFFLE(3, 0, 2, 1));
            rv = _mm_shuffle_ps(rv, rv, _MM_SHUFFLE(3, 1, 0, 2));
        }
        const bool usesAcc = kind == KMAdd || kind == KMSub;
        const __m128 acc = usesAcc ? norm4(_mm_loadu_ps(s.acc)) : _mm_setzero_ps();

        // Single-precision result (separate multiply and add, as on the interpreter).
        __m128 rf;
        switch (kind)
        {
        case KAdd: rf = _mm_add_ps(vs, rv); break;
        case KSub: rf = _mm_sub_ps(vs, rv); break;
        case KMul: rf = _mm_mul_ps(vs, rv); break;
        case KMAdd: rf = _mm_add_ps(acc, _mm_mul_ps(vs, rv)); break;
        default: rf = _mm_sub_ps(acc, _mm_mul_ps(vs, rv)); break;
        }
        if (rhs == ROp)
            rf = _mm_blend_ps(rf, _mm_setzero_ps(), 0x8);

#ifdef EXP_CHEAP_FMAC
        mac = status = sticky = 0u; _mm_storeu_ps(result, rf); return; // timing experiment only
#endif
        // normalizeFmacResult: single operations whose float result is a normal
        // number (strictly inside (min, max)) keep it, with the S flag from its
        // sign; every other dest lane is classified from the exact result.
        constexpr uint64_t singleOperationFlags =
            0xFFull | (0xFull << 0x18u) | (1ull << 0x1Cu) | (1ull << 0x1Eu) |
            (1ull << 0x20u) | (1ull << 0x22u) | (1ull << 0x24u) | (1ull << 0x26u) |
            (1ull << 0x28u) | (1ull << 0x2Au) | (1ull << 0x2Cu);
        const bool singleOperation = op < 64u && ((singleOperationFlags >> op) & 1u) != 0u;
        int fastM = 0;
        if (singleOperation)
        {
            const __m128i mag = _mm_and_si128(_mm_castps_si128(rf), _mm_set1_epi32(0x7FFFFFFF));
            const __m128i normal = _mm_and_si128(_mm_cmpgt_epi32(mag, _mm_set1_epi32(0x00800000)),
                                                 _mm_cmpgt_epi32(_mm_set1_epi32(0x7F7FFFFF), mag));
            fastM = _mm_movemask_ps(_mm_castsi128_ps(normal));
        }
        const int dm = kRev4[dest & 0xFu]; // dest lanes as component bits
        if (singleOperation && (dm & ~fastM) == 0)
        {
            // Every dest lane is a normal float: only S flags, no exact result needed.
            const int sgn = dm & _mm_movemask_ps(rf);
            mac = static_cast<uint32_t>(kRev4[sgn]) << 4u;
            status = sgn ? 2u : 0u;
            sticky = 0u;
            VU1AOT_CNT(0, op);
            _mm_storeu_ps(result, rf);
            return;
        }
        const __m128 zeroOperand = _mm_or_ps(_mm_cmpeq_ps(vs, _mm_setzero_ps()),
                                             _mm_cmpeq_ps(rv, _mm_setzero_ps()));
        if (singleOperation)
        {
            // Lanes whose exact result is provably 0 (from the operands alone, so the float
            // environment does not matter): x*0, x+(-x), x-x. IEEE gives a zero result the same
            // sign in float and double, so rf already holds the value the exact path stores
            // (signed zero), and its sign bit is the exact result's (the S flag). Z is set.
            const __m128 negRv = _mm_xor_ps(rv, _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
            const __m128 zeroExact = kind == KMul ? zeroOperand
                                     : kind == KAdd ? _mm_cmpeq_ps(vs, negRv)
                                                    : _mm_cmpeq_ps(vs, rv);
            const int zm = _mm_movemask_ps(zeroExact);
            if ((dm & ~(fastM | zm)) == 0)
            {
                const int z = dm & zm & ~fastM;
                const int sgn = dm & _mm_movemask_ps(rf);
                mac = static_cast<uint32_t>(kRev4[z]) | (static_cast<uint32_t>(kRev4[sgn]) << 4u);
                status = (z ? 1u : 0u) | (sgn ? 2u : 0u);
                sticky = 0u;
                VU1AOT_CNT(3, op);
                _mm_storeu_ps(result, rf);
                return;
            }
        }
        if (usesAcc)
        {
            // MADD/MSUB fast path. The flags come from the exact result acc +/- p (p = vs*rv in
            // double) and the exact product. Use the float results only where they provably
            // classify the same way; any other dest lane takes the exact path below.
            //  - product: |fl(p)| in [2^-125, 2^127) means p is neither under FLT_MIN nor over
            //    FLT_MAX; an operand of exactly 0 means p == 0 exactly. fl(p) has p's sign.
            //  - result: |rf - exact| <= 2^-24 (|p| + |acc + fl(p)|) < 2^-22 (|acc| + |fl(p)|).
            //    If |rf| >= 2^-20 (|acc| + |fl(p)|), the exact result has rf's sign and lies
            //    within [3/4, 5/4] |rf|, so with |rf| in [2^-100, 2^100] it is a normal float
            //    (no Z/U/O) and rf is stored unchanged, as the exact path would.
            const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
            const __m128 p = _mm_mul_ps(vs, rv);
            const __m128 absP = _mm_and_ps(p, absMask);
            const __m128 absR = _mm_and_ps(rf, absMask);
            const __m128 absA = _mm_and_ps(acc, absMask);
            const __m128 productInRange = _mm_and_ps(_mm_cmpge_ps(absP, _mm_set1_ps(0x1p-125f)),
                                                     _mm_cmplt_ps(absP, _mm_set1_ps(0x1p127f)));
            const __m128 resultSafe = _mm_and_ps(
                _mm_and_ps(_mm_cmpge_ps(absR, _mm_set1_ps(0x1p-100f)), _mm_cmple_ps(absR, _mm_set1_ps(0x1p100f))),
                _mm_cmpge_ps(absR, _mm_mul_ps(_mm_set1_ps(0x1p-20f), _mm_add_ps(absA, absP))));
            // acc == 0 and an exact zero product: the exact result is a signed zero, the same
            // one the float sum gives (Z flag; rf already holds it).
            const __m128 zeroExact = _mm_and_ps(zeroOperand, _mm_cmpeq_ps(acc, _mm_setzero_ps()));
            const int zm = _mm_movemask_ps(zeroExact);
            const int ok = _mm_movemask_ps(_mm_and_ps(_mm_or_ps(productInRange, zeroOperand),
                                                      _mm_or_ps(resultSafe, zeroExact)));
            if ((dm & ~ok) == 0)
            {
                const int z = dm & zm;
                const int sgn = dm & _mm_movemask_ps(rf);
                mac = static_cast<uint32_t>(kRev4[z]) | (static_cast<uint32_t>(kRev4[sgn]) << 4u);
                status = (z ? 1u : 0u) | (sgn ? 2u : 0u);
                sticky = 0u;
                if (dest != 0u)
                {
                    // Lanes with an exact zero product are "small" (|p| < FLT_MIN) but not
                    // underflow; in-range products set no bit. Bit 1: a negative product.
                    const int zeroP = dm & _mm_movemask_ps(_mm_andnot_ps(productInRange, zeroOperand));
                    sticky = (zeroP != 0 ? 1u : 0u) | ((_mm_movemask_ps(p) & dm) != 0 ? 2u : 0u);
                }
                VU1AOT_CNT(1, op);
                _mm_storeu_ps(result, rf);
                return;
            }
        }
        VU1AOT_CNT(2, op);

        // Exact (double) result, used for the flags.
        const __m256d left = _mm256_cvtps_pd(vs);
        const __m256d right = _mm256_cvtps_pd(rv);
        __m256d ex;
        switch (kind)
        {
        case KAdd: ex = _mm256_add_pd(left, right); break;
        case KSub: ex = _mm256_sub_pd(left, right); break;
        case KMul: ex = _mm256_mul_pd(left, right); break;
        case KMAdd: ex = _mm256_add_pd(_mm256_cvtps_pd(acc), _mm256_mul_pd(left, right)); break;
        default: ex = _mm256_sub_pd(_mm256_cvtps_pd(acc), _mm256_mul_pd(left, right)); break;
        }
        if (rhs == ROp)
            ex = _mm256_blend_pd(ex, _mm256_setzero_pd(), 0x8);

        sticky = 0u;
        if (usesAcc && dest != 0u)
        {
            const __m256d product = _mm256_mul_pd(left, right);
            const __m256d magnitude = _mm256_andnot_pd(_mm256_set1_pd(-0.0), product);
            const int zero = _mm256_movemask_pd(_mm256_cmp_pd(magnitude, _mm256_setzero_pd(), _CMP_EQ_OQ));
            const int small = _mm256_movemask_pd(_mm256_cmp_pd(
                magnitude, _mm256_set1_pd(std::numeric_limits<float>::min()), _CMP_LT_OQ));
            const int big = _mm256_movemask_pd(_mm256_cmp_pd(
                magnitude, _mm256_set1_pd(std::numeric_limits<float>::max()), _CMP_GT_OQ));
            sticky = ((small & dm) != 0 ? 1u : 0u) | ((_mm256_movemask_pd(product) & dm) != 0 ? 2u : 0u) |
                     ((small & ~zero & dm) != 0 ? 4u : 0u) | ((big & dm) != 0 ? 8u : 0u);
        }

        const int fast = dm & fastM;
        const int slow = dm & ~fastM;
        const __m256d absx = _mm256_andnot_pd(_mm256_set1_pd(-0.0), ex);
        const int negM = _mm256_movemask_pd(ex);
        const int zeroM = _mm256_movemask_pd(_mm256_cmp_pd(absx, _mm256_setzero_pd(), _CMP_EQ_OQ));
        const int overM = _mm256_movemask_pd(
            _mm256_cmp_pd(absx, _mm256_set1_pd(std::numeric_limits<float>::max()), _CMP_GT_OQ));
        const int underM = _mm256_movemask_pd(
            _mm256_cmp_pd(absx, _mm256_set1_pd(std::numeric_limits<float>::min()), _CMP_LT_OQ)) & ~zeroM;
        const int z = slow & (zeroM | underM);
        const int sgn = (fast & _mm_movemask_ps(rf)) | (slow & negM);
        const int u = slow & underM;
        const int o = slow & overM;
        mac = static_cast<uint32_t>(kRev4[z]) | (static_cast<uint32_t>(kRev4[sgn]) << 4u) |
              (static_cast<uint32_t>(kRev4[u]) << 8u) | (static_cast<uint32_t>(kRev4[o]) << 12u);
        status = (z ? 1u : 0u) | (sgn ? 2u : 0u) | (u ? 4u : 0u) | (o ? 8u : 0u);

        if ((z | o) != 0)
        {
            // Zero / underflow -> signed zero, overflow -> signed max (sign of the exact result).
            const __m128 sign = _mm_and_ps(_mm256_cvtpd_ps(ex), _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
            rf = _mm_blendv_ps(rf, sign, compMask(z));
            rf = _mm_blendv_ps(rf, _mm_or_ps(sign, _mm_castsi128_ps(_mm_set1_epi32(0x7F7FFFFF))), compMask(o));
        }
        _mm_storeu_ps(result, rf);
    }

    // claude-vu1v2: fmac up to its exact (double) path, verbatim; false = that path is needed
    // (the caller then runs the full out-of-line fmac). Results and flags are fmac's.
    VU1AOT_INLINE bool fmacHead(const Ctx &c, uint32_t upper, float *result, uint32_t &mac, uint32_t &status,
                            uint32_t &sticky)
    {
        const VU1State &s = *c.st;
        const uint32_t opcode = upper & 0x3Fu;
        const uint32_t op = opcode >= 0x3Cu ? (upper & 3u) | ((upper >> 4) & 0x7Cu) : opcode;
        const uint8_t dest = DEST(upper);
        const uint8_t fs = FS(upper);
        const uint8_t ft = FT(upper);
        Kind kind = KNone;
        Rhs rhs = RVt;
        fmacKind(upper, kind, rhs);

        // Operands, normalized like the interpreter's (denormal -> 0, Inf/NaN -> max).
#ifdef EXP_NO_NORM
#define norm4(x) (x)
#define normOp(x) (x)
#endif
        __m128 vs = norm4(_mm_loadu_ps(s.vf[fs]));
        __m128 rv;
        switch (rhs)
        {
        case RBc: rv = _mm_set1_ps(normOp(s.vf[ft][op & 3u])); break;
        case RQ: rv = _mm_set1_ps(normOp(s.q)); break;
        case RI: rv = _mm_set1_ps(normOp(s.i)); break;
        default: rv = norm4(_mm_loadu_ps(s.vf[ft])); break;
        }
        if (rhs == ROp)
        {
            // OPMULA/OPMSUB: x = fs.y*ft.z, y = fs.z*ft.x, z = fs.x*ft.y, w = 0.
            vs = _mm_shuffle_ps(vs, vs, _MM_SHUFFLE(3, 0, 2, 1));
            rv = _mm_shuffle_ps(rv, rv, _MM_SHUFFLE(3, 1, 0, 2));
        }
        const bool usesAcc = kind == KMAdd || kind == KMSub;
        const __m128 acc = usesAcc ? norm4(_mm_loadu_ps(s.acc)) : _mm_setzero_ps();
#ifdef EXP_NO_NORM
#undef norm4
#undef normOp
#endif

        // Single-precision result (separate multiply and add, as on the interpreter).
        __m128 rf;
        switch (kind)
        {
        case KAdd: rf = _mm_add_ps(vs, rv); break;
        case KSub: rf = _mm_sub_ps(vs, rv); break;
        case KMul: rf = _mm_mul_ps(vs, rv); break;
        case KMAdd: rf = _mm_add_ps(acc, _mm_mul_ps(vs, rv)); break;
        default: rf = _mm_sub_ps(acc, _mm_mul_ps(vs, rv)); break;
        }
        if (rhs == ROp)
            rf = _mm_blend_ps(rf, _mm_setzero_ps(), 0x8);

#ifdef EXP_CHEAP_FMAC
        mac = status = sticky = 0u; _mm_storeu_ps(result, rf); return true; // timing experiment only
#endif
        // normalizeFmacResult: single operations whose float result is a normal
        // number (strictly inside (min, max)) keep it, with the S flag from its
        // sign; every other dest lane is classified from the exact result.
        constexpr uint64_t singleOperationFlags =
            0xFFull | (0xFull << 0x18u) | (1ull << 0x1Cu) | (1ull << 0x1Eu) |
            (1ull << 0x20u) | (1ull << 0x22u) | (1ull << 0x24u) | (1ull << 0x26u) |
            (1ull << 0x28u) | (1ull << 0x2Au) | (1ull << 0x2Cu);
        const bool singleOperation = op < 64u && ((singleOperationFlags >> op) & 1u) != 0u;
        int fastM = 0;
        if (singleOperation)
        {
            const __m128i mag = _mm_and_si128(_mm_castps_si128(rf), _mm_set1_epi32(0x7FFFFFFF));
            const __m128i normal = _mm_and_si128(_mm_cmpgt_epi32(mag, _mm_set1_epi32(0x00800000)),
                                                 _mm_cmpgt_epi32(_mm_set1_epi32(0x7F7FFFFF), mag));
            fastM = _mm_movemask_ps(_mm_castsi128_ps(normal));
        }
        const int dm = kRev4[dest & 0xFu]; // dest lanes as component bits
        if (singleOperation && (dm & ~fastM) == 0)
        {
            // Every dest lane is a normal float: only S flags, no exact result needed.
            const int sgn = dm & _mm_movemask_ps(rf);
            mac = static_cast<uint32_t>(kRev4[sgn]) << 4u;
            status = sgn ? 2u : 0u;
            sticky = 0u;
            VU1AOT_CNT(0, op);
            _mm_storeu_ps(result, rf);
            return true;
        }
        const __m128 zeroOperand = _mm_or_ps(_mm_cmpeq_ps(vs, _mm_setzero_ps()),
                                             _mm_cmpeq_ps(rv, _mm_setzero_ps()));
        if (singleOperation)
        {
            // Lanes whose exact result is provably 0 (from the operands alone, so the float
            // environment does not matter): x*0, x+(-x), x-x. IEEE gives a zero result the same
            // sign in float and double, so rf already holds the value the exact path stores
            // (signed zero), and its sign bit is the exact result's (the S flag). Z is set.
            const __m128 negRv = _mm_xor_ps(rv, _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
            const __m128 zeroExact = kind == KMul ? zeroOperand
                                     : kind == KAdd ? _mm_cmpeq_ps(vs, negRv)
                                                    : _mm_cmpeq_ps(vs, rv);
            const int zm = _mm_movemask_ps(zeroExact);
            if ((dm & ~(fastM | zm)) == 0)
            {
                const int z = dm & zm & ~fastM;
                const int sgn = dm & _mm_movemask_ps(rf);
                mac = static_cast<uint32_t>(kRev4[z]) | (static_cast<uint32_t>(kRev4[sgn]) << 4u);
                status = (z ? 1u : 0u) | (sgn ? 2u : 0u);
                sticky = 0u;
                VU1AOT_CNT(3, op);
                _mm_storeu_ps(result, rf);
                return true;
            }
        }
        if (usesAcc)
        {
            // MADD/MSUB fast path. The flags come from the exact result acc +/- p (p = vs*rv in
            // double) and the exact product. Use the float results only where they provably
            // classify the same way; any other dest lane takes the exact path below.
            //  - product: |fl(p)| in [2^-125, 2^127) means p is neither under FLT_MIN nor over
            //    FLT_MAX; an operand of exactly 0 means p == 0 exactly. fl(p) has p's sign.
            //  - result: |rf - exact| <= 2^-24 (|p| + |acc + fl(p)|) < 2^-22 (|acc| + |fl(p)|).
            //    If |rf| >= 2^-20 (|acc| + |fl(p)|), the exact result has rf's sign and lies
            //    within [3/4, 5/4] |rf|, so with |rf| in [2^-100, 2^100] it is a normal float
            //    (no Z/U/O) and rf is stored unchanged, as the exact path would.
            const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
            const __m128 p = _mm_mul_ps(vs, rv);
            const __m128 absP = _mm_and_ps(p, absMask);
            const __m128 absR = _mm_and_ps(rf, absMask);
            const __m128 absA = _mm_and_ps(acc, absMask);
            const __m128 productInRange = _mm_and_ps(_mm_cmpge_ps(absP, _mm_set1_ps(0x1p-125f)),
                                                     _mm_cmplt_ps(absP, _mm_set1_ps(0x1p127f)));
            const __m128 resultSafe = _mm_and_ps(
                _mm_and_ps(_mm_cmpge_ps(absR, _mm_set1_ps(0x1p-100f)), _mm_cmple_ps(absR, _mm_set1_ps(0x1p100f))),
                _mm_cmpge_ps(absR, _mm_mul_ps(_mm_set1_ps(0x1p-20f), _mm_add_ps(absA, absP))));
            // acc == 0 and an exact zero product: the exact result is a signed zero, the same
            // one the float sum gives (Z flag; rf already holds it).
            const __m128 zeroExact = _mm_and_ps(zeroOperand, _mm_cmpeq_ps(acc, _mm_setzero_ps()));
            const int zm = _mm_movemask_ps(zeroExact);
            const int ok = _mm_movemask_ps(_mm_and_ps(_mm_or_ps(productInRange, zeroOperand),
                                                      _mm_or_ps(resultSafe, zeroExact)));
            if ((dm & ~ok) == 0)
            {
                const int z = dm & zm;
                const int sgn = dm & _mm_movemask_ps(rf);
                mac = static_cast<uint32_t>(kRev4[z]) | (static_cast<uint32_t>(kRev4[sgn]) << 4u);
                status = (z ? 1u : 0u) | (sgn ? 2u : 0u);
                sticky = 0u;
                if (dest != 0u)
                {
                    // Lanes with an exact zero product are "small" (|p| < FLT_MIN) but not
                    // underflow; in-range products set no bit. Bit 1: a negative product.
                    const int zeroP = dm & _mm_movemask_ps(_mm_andnot_ps(productInRange, zeroOperand));
                    sticky = (zeroP != 0 ? 1u : 0u) | ((_mm_movemask_ps(p) & dm) != 0 ? 2u : 0u);
                }
                VU1AOT_CNT(1, op);
                _mm_storeu_ps(result, rf);
                return true;
            }
        }
        return false;
    }

    // Upper ops without flags: MAX/MINI (bc, i, vt), ITOF*, FTOI*, ABS.
    VU1AOT_INLINE void upperPlain(const Ctx &c, uint32_t upper, float *result)
    {
        const VU1State &s = *c.st;
        const uint32_t op = upper & 0x3Fu;
        const uint8_t fs = FS(upper);
        const uint8_t ft = FT(upper);
        alignas(16) float vs[4];
        alignas(16) float vt[4];
        _mm_store_ps(vs, norm4(_mm_loadu_ps(s.vf[fs])));
        _mm_store_ps(vt, norm4(_mm_loadu_ps(s.vf[ft])));
        const float i = normOp(s.i);
        if (op < 0x3Cu)
        {
            for (int k = 0; k < 4; ++k)
            {
                switch (op)
                {
                case 0x10: case 0x11: case 0x12: case 0x13:
                { const float bc = vt[op & 3u]; result[k] = (vs[k] > bc) ? vs[k] : bc; break; }
                case 0x14: case 0x15: case 0x16: case 0x17:
                { const float bc = vt[op & 3u]; result[k] = (vs[k] < bc) ? vs[k] : bc; break; }
                case 0x1D: result[k] = (vs[k] > i) ? vs[k] : i; break;
                case 0x1F: result[k] = (vs[k] < i) ? vs[k] : i; break;
                case 0x2B: result[k] = (vs[k] > vt[k]) ? vs[k] : vt[k]; break;
                default: result[k] = (vs[k] < vt[k]) ? vs[k] : vt[k]; break; // 0x2F MINI
                }
            }
            return;
        }
        const uint32_t special = (upper & 3u) | ((upper >> 4) & 0x7Cu);
        for (int k = 0; k < 4; ++k)
        {
            int32_t iv = std::bit_cast<int32_t>(s.vf[fs][k]);
            switch (special)
            {
            case 0x10: result[k] = static_cast<float>(iv); break;
            case 0x11: result[k] = static_cast<float>(iv) / 16.0f; break;
            case 0x12: result[k] = static_cast<float>(iv) / 4096.0f; break;
            case 0x13: result[k] = static_cast<float>(iv) / 32768.0f; break;
            case 0x14: result[k] = std::bit_cast<float>(floatToInt(vs[k], 1.0f)); break;
            case 0x15: result[k] = std::bit_cast<float>(floatToInt(vs[k], 16.0f)); break;
            case 0x16: result[k] = std::bit_cast<float>(floatToInt(vs[k], 4096.0f)); break;
            case 0x17: result[k] = std::bit_cast<float>(floatToInt(vs[k], 32768.0f)); break;
            default: result[k] = std::fabs(vs[k]); break; // 0x1D ABS
            }
        }
    }

    // CLIP: the six judgement bits (before shifting into the working clip).
    VU1AOT_INLINE uint32_t clipBits(const Ctx &c, uint32_t upper)
    {
        const VU1State &s = *c.st;
        const uint8_t fs = FS(upper);
        const uint8_t ft = FT(upper);
        const uint32_t wBits = std::bit_cast<uint32_t>(s.vf[ft][3]);
        const int32_t limit = (wBits & 0x7F800000u) != 0u ? static_cast<int32_t>(wBits & 0x7FFFFFFFu) : 0x007FFFFF;
        const auto exceeds = [limit](float value, uint32_t signMask)
        {
            return static_cast<int32_t>(std::bit_cast<uint32_t>(value) ^ signMask) > limit;
        };
        uint32_t flags = 0u;
        if (exceeds(s.vf[fs][0], 0x00000000u)) flags |= 0x01u;
        if (exceeds(s.vf[fs][0], 0x80000000u)) flags |= 0x02u;
        if (exceeds(s.vf[fs][1], 0x00000000u)) flags |= 0x04u;
        if (exceeds(s.vf[fs][1], 0x80000000u)) flags |= 0x08u;
        if (exceeds(s.vf[fs][2], 0x00000000u)) flags |= 0x10u;
        if (exceeds(s.vf[fs][2], 0x80000000u)) flags |= 0x20u;
        return flags;
    }

    // ------------------------------------------------------------------
    // Lower instructions
    // ------------------------------------------------------------------
    struct LowerOut
    {
        alignas(16) float vf[4];
        int32_t vi;
        uint32_t addr;
        alignas(16) uint32_t words[4];
        float q;
        uint32_t qDi;
        float p;
        bool taken;
        uint32_t target;
        uint32_t imm;
    };

    VU1AOT_INLINE float eatan(float value)
    {
        constexpr float coefficients[] = {
            0.999999344348907f, -0.333298563957214f, 0.199465364217758f, -0.13085337519646f,
            0.096420042216778f, -0.055909886956215f, 0.021861229091883f, -0.004054057877511f};
        constexpr float quarterPi = 0.785398185253143f;
        const float squared = value * value;
        float polynomial = coefficients[7];
        for (int index = 6; index >= 0; --index)
            polynomial = coefficients[index] + squared * polynomial;
        return quarterPi + value * polynomial;
    }

    VU1AOT_INLINE float esin(float value)
    {
        constexpr float coefficients[] = {
            1.0f, -0.166666567325592f, 0.008333025500178f, -0.000198074136279f, 0.000002601886990f};
        const float squared = value * value;
        float polynomial = coefficients[4];
        for (int index = 3; index >= 0; --index)
            polynomial = coefficients[index] + squared * polynomial;
        return value * polynomial;
    }

    VU1AOT_INLINE float eexp(float value)
    {
        constexpr float coefficients[] = {
            0.249998688697815f, 0.031257584691048f, 0.002591371303424f,
            0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
        float polynomial = coefficients[5];
        for (int index = 4; index >= 0; --index)
            polynomial = coefficients[index] + value * polynomial;
        polynomial = 1.0f + value * polynomial;
        polynomial *= polynomial;
        polynomial *= polynomial;
        return polynomial != 0.0f ? 1.0f / polynomial : std::numeric_limits<float>::max();
    }

    constexpr uint32_t kDataMask = 0x4000u - 1u;

    // bkReg: VI register whose pre-write value the branch must read (0: none).
    VU1AOT_INLINE void lower(Ctx &c, uint32_t instr, uint32_t pc, uint8_t bkReg, LowerOut &o)
    {
        VU1State &s = *c.st;
        const uint8_t opHi = (instr >> 25) & 0x7F;
        constexpr uint32_t pcMask = 0x3FFFu;
        const auto branchVi = [&](uint8_t reg) -> int32_t
        {
            if (reg == 0u)
                return 0;
            if (bkReg != 0u && reg == bkReg)
                return c.bk;
            return s.vi[reg];
        };
        const auto loadQ = [&](uint32_t addr)
        {
            _mm_store_ps(o.vf, _mm_loadu_ps(reinterpret_cast<const float *>(c.mem + addr)));
        };
        switch (opHi)
        {
        case 0x00: // LQ
        {
            const uint32_t addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            loadQ(addr);
            return;
        }
        case 0x01: // SQ
        {
            o.addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIT(instr)] + IMM11(instr))) * 16u) & kDataMask;
            std::memcpy(o.words, s.vf[FS(instr)], 16);
            return;
        }
        case 0x04: // ILW
        {
            const uint8_t dest = (instr >> 21) & 0xF;
            const uint32_t addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            const int comp = (dest & 0x8) ? 0 : (dest & 0x4) ? 1 : (dest & 0x2) ? 2 : 3;
            uint32_t v;
            std::memcpy(&v, c.mem + addr + comp * 4, 4);
            o.vi = static_cast<int32_t>(static_cast<int16_t>(v & 0xFFFF));
            return;
        }
        case 0x05: // ISW
        {
            o.addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            const uint32_t val = static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIT(instr)] & 0xFFFF));
            o.words[0] = o.words[1] = o.words[2] = o.words[3] = val;
            return;
        }
        case 0x08: // IADDIU
        {
            const int16_t imm = static_cast<int16_t>((instr & 0x7FF) | ((instr >> 10) & 0x7800));
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] + imm);
            return;
        }
        case 0x09: // ISUBIU
        {
            const int16_t imm = static_cast<int16_t>((instr & 0x7FF) | ((instr >> 10) & 0x7800));
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] - imm);
            return;
        }
        case 0x10: o.vi = ((s.clip & 0xFFFFFF) == (instr & 0xFFFFFF)) ? 1 : 0; return;          // FCEQ
        case 0x11: o.imm = instr & 0xFFFFFFu; return;                                              // FCSET
        case 0x12: o.vi = ((s.clip & (instr & 0xFFFFFF)) != 0) ? 1 : 0; return;                  // FCAND
        case 0x13: o.vi = ((s.clip | (instr & 0xFFFFFF)) == 0xFFFFFF) ? 1 : 0; return;           // FCOR
        case 0x14: case 0x15: case 0x16: case 0x17:
        {
            const uint16_t imm12 = static_cast<uint16_t>((((instr >> 21) & 0x1u) << 11) | (instr & 0x7FFu));
            if (opHi == 0x14)
                o.vi = ((s.status & 0xFFFu) == imm12) ? 1 : 0;
            else if (opHi == 0x15)
                o.imm = imm12;
            else if (opHi == 0x16)
                o.vi = static_cast<int32_t>((s.status & 0xFFFu) & imm12);
            else
                o.vi = static_cast<int32_t>((s.status & 0xFFFu) | imm12);
            return;
        }
        case 0x18: o.vi = ((s.mac & 0xFFFF) == static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIS(instr)]))) ? 1 : 0; return;
        case 0x1A: o.vi = static_cast<int32_t>(s.mac & static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIS(instr)]))); return;
        case 0x1B: o.vi = static_cast<int32_t>(s.mac | static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIS(instr)]))); return;
        case 0x1C: o.vi = static_cast<int32_t>(s.clip & 0x0FFFu); return; // FCGET
        case 0x20: // B
            o.taken = true;
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
            return;
        case 0x21: // BAL
            o.taken = true;
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
            o.vi = static_cast<int32_t>((pc + 16) / 8);
            return;
        case 0x24: // JR
            o.taken = true;
            o.target = (static_cast<uint32_t>(static_cast<uint16_t>(branchVi(VIS(instr)))) * 8u) & pcMask;
            return;
        case 0x25: // JALR
            o.taken = true;
            o.target = (static_cast<uint32_t>(static_cast<uint16_t>(branchVi(VIS(instr)))) * 8u) & pcMask;
            o.vi = static_cast<int32_t>((pc + 16) / 8);
            return;
        case 0x28: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) == static_cast<int16_t>(branchVi(VIT(instr))); break;
        case 0x29: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) != static_cast<int16_t>(branchVi(VIT(instr))); break;
        case 0x2C: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) < 0; break;
        case 0x2D: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) > 0; break;
        case 0x2E: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) <= 0; break;
        case 0x2F: o.taken = static_cast<int16_t>(branchVi(VIS(instr))) >= 0; break;
        default: break;
        }
        if (opHi >= 0x28 && opHi <= 0x2F)
        {
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
            return;
        }

        // opHi == 0x40
        const uint8_t funct = instr & 0x3Fu;
        const uint8_t vfT = FT(instr);
        const uint8_t vfS = FS(instr);
        const uint8_t viT = VIT(instr);
        const uint8_t viS = VIS(instr);
        switch (funct)
        {
        case 0x30: o.vi = static_cast<int16_t>(s.vi[viS] + s.vi[viT]); return; // IADD
        case 0x31: o.vi = static_cast<int16_t>(s.vi[viS] - s.vi[viT]); return; // ISUB
        case 0x32:
        {
            const int16_t imm5 = static_cast<int16_t>(static_cast<int32_t>((instr >> 6) & 0x1F) << 27 >> 27);
            o.vi = static_cast<int16_t>(s.vi[viS] + imm5);
            return;
        }
        case 0x34: o.vi = s.vi[viS] & s.vi[viT]; return; // IAND
        case 0x35: o.vi = s.vi[viS] | s.vi[viT]; return; // IOR
        default: break;
        }
        const uint8_t funct2 = static_cast<uint8_t>((instr & 0x3u) | ((instr >> 4) & 0x7Cu));
        switch (funct2)
        {
        case 0x30: _mm_store_ps(o.vf, _mm_loadu_ps(s.vf[vfS])); return; // MOVE
        case 0x31: o.vf[0] = s.vf[vfS][1]; o.vf[1] = s.vf[vfS][2]; o.vf[2] = s.vf[vfS][3]; o.vf[3] = s.vf[vfS][0]; return;
        case 0x34: // LQI
            loadQ((static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viS])) * 16u) & kDataMask);
            o.vi = static_cast<int16_t>(s.vi[viS] + 1);
            return;
        case 0x35: // SQI
            o.addr = (static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viT])) * 16u) & kDataMask;
            std::memcpy(o.words, s.vf[vfS], 16);
            o.vi = static_cast<int16_t>(s.vi[viT] + 1);
            return;
        case 0x36: // LQD
        {
            const int32_t v = viS != 0 ? static_cast<int16_t>(s.vi[viS] - 1) : 0;
            o.vi = v;
            loadQ((static_cast<uint32_t>(static_cast<uint16_t>(v)) * 16u) & kDataMask);
            return;
        }
        case 0x37: // SQD
        {
            const int32_t v = viT != 0 ? static_cast<int16_t>(s.vi[viT] - 1) : 0;
            o.vi = v;
            o.addr = (static_cast<uint32_t>(static_cast<uint16_t>(v)) * 16u) & kDataMask;
            std::memcpy(o.words, s.vf[vfS], 16);
            return;
        }
        case 0x38: // DIV
        {
            const int fsf = (instr >> 21) & 0x3;
            const int ftf = (instr >> 23) & 0x3;
            const float num = normOp(s.vf[vfS][fsf]);
            const float den = normOp(s.vf[vfT][ftf]);
            uint32_t statusDi = 0u;
            float result = 0.0f;
            if (den == 0.0f)
            {
                statusDi = num == 0.0f ? 0x10u : 0x20u;
                result = std::signbit(num) != std::signbit(den) ? -std::numeric_limits<float>::max()
                                                                : std::numeric_limits<float>::max();
            }
            else
                result = num / den;
            o.q = normResult(normResult(result));
            o.qDi = statusDi & 0x30u;
            return;
        }
        case 0x39: // SQRT
        {
            const int ftf = (instr >> 23) & 0x3;
            const float val = normOp(s.vf[vfT][ftf]);
            o.q = normResult(std::sqrt(std::fabs(val)));
            o.qDi = val < 0.0f ? 0x10u : 0u;
            return;
        }
        case 0x3A: // RSQRT
        {
            const int fsf = (instr >> 21) & 0x3;
            const int ftf = (instr >> 23) & 0x3;
            const float num = normOp(s.vf[vfS][fsf]);
            const float radicand = normOp(s.vf[vfT][ftf]);
            const float den = std::sqrt(std::fabs(radicand));
            uint32_t statusDi = radicand < 0.0f ? 0x10u : 0u;
            float result = 0.0f;
            if (den != 0.0f)
                result = num / den;
            else
            {
                statusDi = num == 0.0f ? 0x10u : 0x20u;
                result = std::signbit(num) ? -std::numeric_limits<float>::max() : std::numeric_limits<float>::max();
            }
            o.q = normResult(normResult(result));
            o.qDi = statusDi & 0x30u;
            return;
        }
        case 0x3C: // MTIR
        {
            const uint32_t comp = (instr >> 21) & 0x3u;
            const uint32_t fval = std::bit_cast<uint32_t>(s.vf[vfS][comp]);
            o.vi = static_cast<int32_t>(static_cast<int16_t>(fval & 0xFFFF));
            return;
        }
        case 0x3D: // MFIR
        {
            const int32_t val = static_cast<int32_t>(static_cast<int16_t>(s.vi[viS] & 0xFFFF));
            o.vf[0] = o.vf[1] = o.vf[2] = o.vf[3] = std::bit_cast<float>(val);
            return;
        }
        case 0x3E: // ILWR
        {
            const uint8_t dest = (instr >> 21) & 0xF;
            const uint32_t addr = (static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viS])) * 16u) & kDataMask;
            const int comp = (dest & 0x8) ? 0 : (dest & 0x4) ? 1 : (dest & 0x2) ? 2 : 3;
            uint32_t v;
            std::memcpy(&v, c.mem + addr + comp * 4, 4);
            o.vi = static_cast<int32_t>(static_cast<int16_t>(v & 0xFFFF));
            return;
        }
        case 0x3F: // ISWR
        {
            o.addr = (static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viS])) * 16u) & kDataMask;
            const uint32_t val = static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viT] & 0xFFFF));
            o.words[0] = o.words[1] = o.words[2] = o.words[3] = val;
            return;
        }
        case 0x40: // RNEXT
        {
            const uint32_t x = (s.r >> 4) & 1u;
            const uint32_t y = (s.r >> 22) & 1u;
            s.r = ((s.r << 1) ^ x ^ y) & 0x007FFFFFu;
            s.r |= 0x3F800000u;
            const float value = std::bit_cast<float>(s.r);
            o.vf[0] = o.vf[1] = o.vf[2] = o.vf[3] = value;
            return;
        }
        case 0x41: // RGET
        {
            const float value = std::bit_cast<float>(s.r);
            o.vf[0] = o.vf[1] = o.vf[2] = o.vf[3] = value;
            return;
        }
        case 0x42: // RINIT
            s.r = 0x3F800000u | (std::bit_cast<uint32_t>(s.vf[vfS][(instr >> 21) & 3u]) & 0x007FFFFFu);
            return;
        case 0x43: // RXOR
            s.r = 0x3F800000u | ((s.r ^ std::bit_cast<uint32_t>(s.vf[vfS][(instr >> 21) & 3u])) & 0x007FFFFFu);
            return;
        case 0x64: o.vf[0] = o.vf[1] = o.vf[2] = o.vf[3] = s.p; return; // MFP
        case 0x68: o.vi = static_cast<int32_t>(s.top & 0x3FFu); return;
        case 0x69: o.vi = static_cast<int32_t>(s.itop & 0x3FFu); return;
        case 0x6C: o.addr = static_cast<uint32_t>(static_cast<uint16_t>(s.vi[viS])); return; // XGKICK
        case 0x70: case 0x71: case 0x72: case 0x73:
        {
            const float x = normOp(s.vf[vfS][0]);
            const float y = normOp(s.vf[vfS][1]);
            const float z = normOp(s.vf[vfS][2]);
            const float sum = x * x + y * y + z * z;
            float r;
            if (funct2 == 0x70)
                r = sum;
            else if (funct2 == 0x71)
                r = sum != 0.0f ? 1.0f / sum : sum;
            else if (funct2 == 0x72)
                r = std::sqrt(sum);
            else
            {
                const float len = std::sqrt(sum);
                r = len != 0.0f ? 1.0f / len : len;
            }
            o.p = normResult(r);
            return;
        }
        case 0x74:
        {
            const float x = normOp(s.vf[vfS][0]);
            const float y = normOp(s.vf[vfS][1]);
            o.p = normResult(x != 0.0f ? eatan(y / x) : 0.0f);
            return;
        }
        case 0x75:
        {
            const float x = normOp(s.vf[vfS][0]);
            const float z = normOp(s.vf[vfS][2]);
            o.p = normResult(x != 0.0f ? eatan(z / x) : 0.0f);
            return;
        }
        case 0x76:
        {
            float sum = 0.0f;
            for (uint32_t component = 0; component < 4u; ++component)
                sum += normOp(s.vf[vfS][component]);
            o.p = normResult(sum);
            return;
        }
        case 0x77:
        {
            const float value = normOp(s.vf[vfS][(instr >> 21) & 3u]);
            float result = value;
            if (result >= 0.0f)
            {
                result = std::sqrt(result);
                if (result != 0.0f)
                    result = 1.0f / result;
            }
            o.p = normResult(result);
            return;
        }
        case 0x78:
        {
            const float value = normOp(s.vf[vfS][(instr >> 21) & 3u]);
            o.p = normResult(value >= 0.0f ? std::sqrt(value) : value);
            return;
        }
        case 0x79: o.p = normResult(esin(normOp(s.vf[vfS][(instr >> 21) & 3u]))); return;
        case 0x7A:
        {
            const float value = normOp(s.vf[vfS][(instr >> 21) & 3u]);
            o.p = normResult(value != 0.0f ? 1.0f / value : value);
            return;
        }
        case 0x7C: o.p = normResult(eatan(normOp(s.vf[vfS][(instr >> 21) & 3u]))); return;
        case 0x7D: o.p = normResult(eexp(normOp(s.vf[vfS][(instr >> 21) & 3u]))); return;
        default: return; // WAITQ, WAITP, NOP
        }
    }

    // ------------------------------------------------------------------
    // Commits
    // ------------------------------------------------------------------
    VU1AOT_INLINE void commitStore(Ctx &c, int slot, uint64_t cycle)
    {
        if (c.kickActive)
            c.kickAdvance(c, cycle - 1u);
        uint32_t *dst = reinterpret_cast<uint32_t *>(c.mem + c.stAddr[slot]);
        const uint8_t mask = c.stMask[slot];
        if (mask == 0xFu)
            std::memcpy(dst, c.stWords[slot], 16);
        else
        {
            for (uint32_t component = 0; component < 4u; ++component)
                if ((mask & laneBit(component)) != 0u)
                    dst[component] = c.stWords[slot][component];
        }
        if (c.kickActive)
            c.kickMemoryChanged(c);
    }

    VU1AOT_INLINE void commitStatus(Ctx &c, int slot)
    {
        const uint32_t current = c.flStatus[slot] & 0xFu;
        c.st->status = (c.st->status & 0xFF0u) | current | ((current | c.flSticky[slot]) << 6);
    }

    // claude-vu1reg: the same commits on a local copy of the status register (stl, loaded at the
    // chunk's entry), written through to the state so every reader still sees it. Removes the
    // load-after-store chain through c.st->status from one instruction to the next.
    VU1AOT_INLINE void commitStatusL(Ctx &c, uint32_t &stl, int slot)
    {
        const uint32_t current = c.flStatus[slot] & 0xFu;
        stl = (stl & 0xFF0u) | current | ((current | c.flSticky[slot]) << 6);
        c.st->status = stl;
    }
    VU1AOT_INLINE void commitStickyL(Ctx &c, uint32_t &stl, int slot)
    {
        stl = (stl & 0x03Fu) | (c.flStatus[slot] & 0xFC0u);
        c.st->status = stl;
    }
    VU1AOT_INLINE void commitQL(Ctx &c, uint32_t &stl)
    {
        c.st->q = c.fdivVal;
        const uint32_t currentDi = c.fdivDi & 0x30u;
        stl = (stl & 0xFCFu) | currentDi | (currentDi << 6);
        c.st->status = stl;
    }

    VU1AOT_INLINE void commitSticky(Ctx &c, int slot)
    {
        c.st->status = (c.st->status & 0x03Fu) | (c.flStatus[slot] & 0xFC0u);
    }

    VU1AOT_INLINE void commitQ(Ctx &c)
    {
        c.st->q = c.fdivVal;
        const uint32_t currentDi = c.fdivDi & 0x30u;
        c.st->status = (c.st->status & 0xFCFu) | currentDi | (currentDi << 6);
    }

    // One small function per distinct instruction word: the generated
    // programs call these, so the compiler optimizes each instruction once
    // and the program functions stay small.
    template <uint32_t U>
    VU1AOT_NOINLINE void fmacT(Ctx &c, float *out, int flagSlot)
    {
#ifdef EXP_NO_FMAC
        (void)c; (void)out; (void)flagSlot; return; // timing experiment only
#endif
        alignas(16) float r[4];
        uint32_t mac, status, sticky;
        fmac(c, U, r, mac, status, sticky);
        _mm_storeu_ps(out, _mm_load_ps(r));
        if (flagSlot >= 0)
        {
            c.flMac[flagSlot] = mac;
            c.flStatus[flagSlot] = status;
            c.flSticky[flagSlot] = sticky;
        }
    }

    // claude-vu1v2: fast paths inline, the exact path through fmacT.
    template <uint32_t U>
    VU1AOT_INLINE void fmacI(Ctx &c, float *out, int flagSlot)
    {
        alignas(16) float r[4];
        uint32_t mac, status, sticky;
        if (!fmacHead(c, U, r, mac, status, sticky))
        {
            fmacT<U>(c, out, flagSlot);
            return;
        }
        _mm_storeu_ps(out, _mm_load_ps(r));
        if (flagSlot >= 0)
        {
            c.flMac[flagSlot] = mac;
            c.flStatus[flagSlot] = status;
            c.flSticky[flagSlot] = sticky;
        }
    }

    // claude-vu1reg (xform_flags.py): an FMAC whose MAC value and status current bits are
    // overwritten before anything reads them. Only its sticky contribution matters, and the
    // fast path can only add the Z and S sticky bits (status/sticky values within bits 0-1):
    // once both are set (no FSSET in these programs, nothing else clears them) it adds nothing.
    template <uint32_t U>
    VU1AOT_INLINE void fmacL(Ctx &c, float *out, int flagSlot)
    {
        alignas(16) float r[4];
        uint32_t mac, status, sticky;
        if (!fmacHead(c, U, r, mac, status, sticky))
        {
            fmacT<U>(c, out, flagSlot);
            return;
        }
        _mm_storeu_ps(out, _mm_load_ps(r));
        if ((c.st->status & 0xC0u) == 0xC0u)
        {
            c.flStatus[flagSlot] = 0u;
            c.flSticky[flagSlot] = 0u;
        }
        else
        {
            c.flStatus[flagSlot] = status;
            c.flSticky[flagSlot] = sticky;
        }
    }

    // claude-vu1reg: the sticky part of commitStatus, for a commit whose current bits are dead.
    VU1AOT_INLINE void commitStickyD(Ctx &c, int slot)
    {
        const uint32_t v = (c.flStatus[slot] & 0xFu) | c.flSticky[slot];
        if (v != 0u)
            c.st->status |= v << 6;
    }

    template <uint32_t U>
    VU1AOT_NOINLINE void plainT(Ctx &c, float *out)
    {
        alignas(16) float r[4];
        upperPlain(c, U, r);
        _mm_storeu_ps(out, _mm_load_ps(r));
    }

    // claude-vu1reg: upperPlain with SIMD lanes, inline. Same results lane for lane:
    // MAX/MINI keep (vs > x) ? vs : x / (vs < x) ? vs : x (maxps/minps operand order),
    // ITOF converts with the current rounding mode and scales by an exact power of two, FTOI
    // scales exactly (power of two, operands normalized) and saturates like floatToInt.
    template <uint32_t U>
    VU1AOT_INLINE void plainV(Ctx &c, float *out)
    {
        const VU1State &s = *c.st;
        constexpr uint32_t op = U & 0x3Fu;
        constexpr uint8_t fs = static_cast<uint8_t>((U >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((U >> 16) & 0x1Fu);
        if constexpr (op < 0x3Cu)
        {
            const __m128 vs = norm4(_mm_loadu_ps(s.vf[fs]));
            __m128 x;
            if constexpr (op <= 0x17u)
                x = _mm_set1_ps(normOp(s.vf[ft][op & 3u]));
            else if constexpr (op == 0x1Du || op == 0x1Fu)
                x = _mm_set1_ps(normOp(s.i));
            else
                x = norm4(_mm_loadu_ps(s.vf[ft]));
            constexpr bool isMax = (op >= 0x10u && op <= 0x13u) || op == 0x1Du || op == 0x2Bu;
            _mm_storeu_ps(out, isMax ? _mm_max_ps(vs, x) : _mm_min_ps(vs, x));
            return;
        }
        else
        {
            constexpr uint32_t special = (U & 3u) | ((U >> 4) & 0x7Cu);
            if constexpr (special >= 0x10u && special <= 0x13u)
            {
                constexpr float k = special == 0x10u ? 1.0f : special == 0x11u ? 1.0f / 16.0f
                                  : special == 0x12u ? 1.0f / 4096.0f : 1.0f / 32768.0f;
                const __m128 f = _mm_cvtepi32_ps(_mm_castps_si128(_mm_loadu_ps(s.vf[fs])));
                _mm_storeu_ps(out, special == 0x10u ? f : _mm_mul_ps(f, _mm_set1_ps(k)));
            }
            else if constexpr (special >= 0x14u && special <= 0x17u)
            {
                constexpr float k = special == 0x14u ? 1.0f : special == 0x15u ? 16.0f
                                  : special == 0x16u ? 4096.0f : 32768.0f;
                const __m128 v = _mm_mul_ps(norm4(_mm_loadu_ps(s.vf[fs])), _mm_set1_ps(k));
                const __m128i t = _mm_cvttps_epi32(v);
                const __m128 big = _mm_cmpge_ps(v, _mm_set1_ps(2147483648.0f));
                _mm_storeu_ps(out, _mm_blendv_ps(_mm_castsi128_ps(t),
                                                 _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)), big));
            }
            else
            {
                _mm_storeu_ps(out, _mm_andnot_ps(_mm_set1_ps(-0.0f), norm4(_mm_loadu_ps(s.vf[fs]))));
            }
        }
    }

    // claude-vu1v2: the same, force-inlined.
    template <uint32_t U>
    VU1AOT_INLINE void plainI(Ctx &c, float *out)
    {
        alignas(16) float r[4];
        upperPlain(c, U, r);
        _mm_storeu_ps(out, _mm_load_ps(r));
    }

    template <uint32_t U>
    VU1AOT_NOINLINE uint32_t clipT(const Ctx &c)
    {
        return clipBits(c, U);
    }

    template <uint32_t L>
    VU1AOT_NOINLINE void lowerT(Ctx &c, uint32_t pc, uint8_t bkReg, LowerOut &o)
    {
        lower(c, L, pc, bkReg, o);
    }

    // claude-vu1v2: the same, force-inlined (simple lower ops only, chosen by aot_gen). The op is
    // picked at compile time and only its case of lower() is emitted (copied verbatim), so the
    // compiler never has to inline and prune the whole switch (that made the programs file take
    // ~50 minutes to compile). Ops not listed here go through lower() itself.
    VU1AOT_INLINE int32_t lowerBranchVi(const Ctx &c, uint8_t bkReg, uint8_t reg)
    {
        if (reg == 0u)
            return 0;
        if (bkReg != 0u && reg == bkReg)
            return c.bk;
        return c.st->vi[reg];
    }

    template <uint32_t L>
    VU1AOT_INLINE void lowerI(Ctx &c, uint32_t pc, uint8_t bkReg, LowerOut &o)
    {
        VU1State &s = *c.st;
        constexpr uint32_t instr = L;
        constexpr uint8_t opHi = (instr >> 25) & 0x7F;
        constexpr uint32_t pcMask = 0x3FFFu;
        constexpr uint8_t funct = instr & 0x3Fu;
        constexpr uint8_t funct2 = static_cast<uint8_t>((instr & 0x3u) | ((instr >> 4) & 0x7Cu));
        if constexpr (opHi == 0x00) // LQ
        {
            const uint32_t addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            _mm_store_ps(o.vf, _mm_loadu_ps(reinterpret_cast<const float *>(c.mem + addr)));
        }
        else if constexpr (opHi == 0x01) // SQ
        {
            o.addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIT(instr)] + IMM11(instr))) * 16u) & kDataMask;
            std::memcpy(o.words, s.vf[FS(instr)], 16);
        }
        else if constexpr (opHi == 0x04) // ILW
        {
            constexpr uint8_t dest = (instr >> 21) & 0xF;
            const uint32_t addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            constexpr int comp = (dest & 0x8) ? 0 : (dest & 0x4) ? 1 : (dest & 0x2) ? 2 : 3;
            uint32_t v;
            std::memcpy(&v, c.mem + addr + comp * 4, 4);
            o.vi = static_cast<int32_t>(static_cast<int16_t>(v & 0xFFFF));
        }
        else if constexpr (opHi == 0x05) // ISW
        {
            o.addr = (static_cast<uint32_t>(static_cast<int32_t>(s.vi[VIS(instr)] + IMM11(instr))) * 16u) & kDataMask;
            const uint32_t val = static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIT(instr)] & 0xFFFF));
            o.words[0] = o.words[1] = o.words[2] = o.words[3] = val;
        }
        else if constexpr (opHi == 0x08) // IADDIU
        {
            constexpr int16_t imm = static_cast<int16_t>((instr & 0x7FF) | ((instr >> 10) & 0x7800));
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] + imm);
        }
        else if constexpr (opHi == 0x09) // ISUBIU
        {
            constexpr int16_t imm = static_cast<int16_t>((instr & 0x7FF) | ((instr >> 10) & 0x7800));
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] - imm);
        }
        else if constexpr (opHi == 0x20) // B
        {
            o.taken = true;
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
        }
        else if constexpr (opHi == 0x21) // BAL
        {
            o.taken = true;
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
            o.vi = static_cast<int32_t>((pc + 16) / 8);
        }
        else if constexpr (opHi == 0x28 || opHi == 0x29 || (opHi >= 0x2C && opHi <= 0x2F))
        {
            if constexpr (opHi == 0x28)
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) == static_cast<int16_t>(lowerBranchVi(c, bkReg, VIT(instr)));
            else if constexpr (opHi == 0x29)
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) != static_cast<int16_t>(lowerBranchVi(c, bkReg, VIT(instr)));
            else if constexpr (opHi == 0x2C)
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) < 0;
            else if constexpr (opHi == 0x2D)
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) > 0;
            else if constexpr (opHi == 0x2E)
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) <= 0;
            else
                o.taken = static_cast<int16_t>(lowerBranchVi(c, bkReg, VIS(instr))) >= 0;
            o.target = (pc + 8 + IMM11(instr) * 8) & pcMask;
        }
        else if constexpr (opHi == 0x40 && funct == 0x30) // IADD
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] + s.vi[VIT(instr)]);
        else if constexpr (opHi == 0x40 && funct == 0x31) // ISUB
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] - s.vi[VIT(instr)]);
        else if constexpr (opHi == 0x40 && funct == 0x32) // IADDI
        {
            constexpr int16_t imm5 = static_cast<int16_t>(static_cast<int32_t>((instr >> 6) & 0x1F) << 27 >> 27);
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] + imm5);
        }
        else if constexpr (opHi == 0x40 && funct == 0x34) // IAND
            o.vi = s.vi[VIS(instr)] & s.vi[VIT(instr)];
        else if constexpr (opHi == 0x40 && funct == 0x35) // IOR
            o.vi = s.vi[VIS(instr)] | s.vi[VIT(instr)];
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x30) // MOVE
            _mm_store_ps(o.vf, _mm_loadu_ps(s.vf[FS(instr)]));
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x31) // MR32
        {
            o.vf[0] = s.vf[FS(instr)][1]; o.vf[1] = s.vf[FS(instr)][2]; o.vf[2] = s.vf[FS(instr)][3]; o.vf[3] = s.vf[FS(instr)][0];
        }
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x34) // LQI
        {
            const uint32_t addr = (static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIS(instr)])) * 16u) & kDataMask;
            _mm_store_ps(o.vf, _mm_loadu_ps(reinterpret_cast<const float *>(c.mem + addr)));
            o.vi = static_cast<int16_t>(s.vi[VIS(instr)] + 1);
        }
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x35) // SQI
        {
            o.addr = (static_cast<uint32_t>(static_cast<uint16_t>(s.vi[VIT(instr)])) * 16u) & kDataMask;
            std::memcpy(o.words, s.vf[FS(instr)], 16);
            o.vi = static_cast<int16_t>(s.vi[VIT(instr)] + 1);
        }
        // claude-vu1reg (xform_lower.py): more ops inline, copied from lower().
        else if constexpr (opHi == 0x10) // FCEQ
            o.vi = ((s.clip & 0xFFFFFF) == (instr & 0xFFFFFF)) ? 1 : 0;
        else if constexpr (opHi == 0x12) // FCAND
            o.vi = ((s.clip & (instr & 0xFFFFFF)) != 0) ? 1 : 0;
        else if constexpr (opHi == 0x13) // FCOR
            o.vi = ((s.clip | (instr & 0xFFFFFF)) == 0xFFFFFF) ? 1 : 0;
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x38) // DIV
        {
            const int fsf = (instr >> 21) & 0x3;
            const int ftf = (instr >> 23) & 0x3;
            const float num = normOp(s.vf[FS(instr)][fsf]);
            const float den = normOp(s.vf[FT(instr)][ftf]);
            uint32_t statusDi = 0u;
            float result = 0.0f;
            if (den == 0.0f)
            {
                statusDi = num == 0.0f ? 0x10u : 0x20u;
                result = std::signbit(num) != std::signbit(den) ? -std::numeric_limits<float>::max()
                                                                : std::numeric_limits<float>::max();
            }
            else
                result = num / den;
            o.q = normResult(normResult(result));
            o.qDi = statusDi & 0x30u;
        }
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x3C) // MTIR
        {
            const uint32_t comp = (instr >> 21) & 0x3u;
            const uint32_t fval = std::bit_cast<uint32_t>(s.vf[FS(instr)][comp]);
            o.vi = static_cast<int32_t>(static_cast<int16_t>(fval & 0xFFFF));
        }
        else if constexpr (opHi == 0x40 && funct >= 0x3C && funct2 == 0x64) // MFP
        {
            o.vf[0] = o.vf[1] = o.vf[2] = o.vf[3] = s.p;
        }
        else
            lower(c, L, pc, bkReg, o);
    }

    // claude-vu1reg (xform_regs.py): the same operations, also returning the result, so the commit
    // (blendV) can take it from a register. The staging slot is still written (write-through):
    // handoffs and the next chunk read it from there.
    template <uint32_t U>
    VU1AOT_INLINE __m128 fmacIv(Ctx &c, float *out, int flagSlot)
    {
        alignas(16) float r[4];
        uint32_t mac, status, sticky;
        if (!fmacHead(c, U, r, mac, status, sticky))
        {
            fmacT<U>(c, out, flagSlot);
            return _mm_loadu_ps(out);
        }
        const __m128 v = _mm_load_ps(r);
        _mm_storeu_ps(out, v);
        if (flagSlot >= 0)
        {
            c.flMac[flagSlot] = mac;
            c.flStatus[flagSlot] = status;
            c.flSticky[flagSlot] = sticky;
        }
        return v;
    }
    template <uint32_t U>
    VU1AOT_INLINE __m128 fmacLv(Ctx &c, float *out, int flagSlot)
    {
        alignas(16) float r[4];
        uint32_t mac, status, sticky;
        if (!fmacHead(c, U, r, mac, status, sticky))
        {
            fmacT<U>(c, out, flagSlot);
            return _mm_loadu_ps(out);
        }
        const __m128 v = _mm_load_ps(r);
        _mm_storeu_ps(out, v);
        if ((c.st->status & 0xC0u) == 0xC0u)
        {
            c.flStatus[flagSlot] = 0u;
            c.flSticky[flagSlot] = 0u;
        }
        else
        {
            c.flStatus[flagSlot] = status;
            c.flSticky[flagSlot] = sticky;
        }
        return v;
    }
    template <uint32_t U>
    VU1AOT_INLINE __m128 plainVv(Ctx &c, float *out)
    {
        plainV<U>(c, out);
        return _mm_loadu_ps(out);
    }
    VU1AOT_INLINE void blendV(float *reg, __m128 value, uint8_t lanes)
    {
        if (lanes == 0xFu)
        {
            _mm_storeu_ps(reg, value);
            return;
        }
        const __m128 mask = _mm_load_ps(reinterpret_cast<const float *>(kLaneMask[lanes & 0xFu]));
        _mm_storeu_ps(reg, _mm_blendv_ps(_mm_loadu_ps(reg), value, mask));
    }

    // Scratch for upper results that are not written anywhere (dest 0 / VF0).
    inline thread_local alignas(16) float t_discard[4];
}
