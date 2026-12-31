// claude-iopfast2 (written and fuzzed first in claude-iopwarm): the IOP fast path's batch loop with
// the CPU's pc, branch delay and load delay state kept in locals for the whole batch
// (iopfast2::runPlain). Instruction for instruction it does what iopfast::exec does (claude-iopfast,
// as patched by claude-iopret) when the old fastBatch calls it in a loop: same register writes in
// the same order, same load and branch delay handling, same RAM and ownership-byte stores, same
// refusals (anything exec refuses ends the batch before that instruction changes anything).
//
// What the caller (IopEmulator::Impl::fastBatch) must do:
// * check the pending-interrupt condition once before the batch. Nothing in a batch can change it:
//   runPlain only writes GPRs, HI/LO and IOP RAM, never COP0 or IO registers.
// * handle the stops: StopStep (the old loop's `break`: the instruction goes to step()), StopHook
//   (pc is marked in HookBits: a loop top where iopscan's or iopvoice's skip may act), StopLimit.
#pragma once
#include <cstdint>
#include <cstring>

namespace iopfast2
{
    enum Stop : uint32_t
    {
        StopLimit = 0,
        StopStep,
        StopHook,
    };

    // One bit per IOP RAM word: pcs where the caller's loop-skip hooks (iopscan, iopvoice) look.
    struct HookBits
    {
        uint64_t bits[(2u * 1024u * 1024u) / 4u / 64u] = {};
        void set(uint32_t phys) { bits[phys >> 8] |= 1ull << ((phys >> 2) & 63u); }
        bool test(uint32_t phys) const { return ((bits[phys >> 8] >> ((phys >> 2) & 63u)) & 1u) != 0u; }
    };

    // Store undo log for the check mode: every store touches only the aligned word at phys & ~3.
    struct UndoEntry
    {
        uint32_t phys;
        uint8_t ram[4];
        uint8_t owned[4];
    };

    // retFast: claude-iopret mode 1 (plain jr ra in the fast path); false = mode 0.
    template <bool Log, class Cpu>
    __forceinline uint64_t runPlain(Cpu &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast,
                                    const HookBits &hooks, uint32_t &stop, UndoEntry *undo = nullptr, size_t *undoCount = nullptr)
    {
        constexpr uint32_t ramSize = 2u * 1024u * 1024u;
        uint32_t *const g = cpu.gpr.data();
        uint32_t pc = cpu.pc;
        bool bp = cpu.branchPending;
        uint32_t bt = cpu.branchTarget;
        bool pl = cpu.pendingLoad;
        uint32_t plr = cpu.pendingLoadReg;
        uint32_t plv = cpu.pendingLoadValue;
        uint32_t hi = cpu.hi, lo = cpu.lo;
        uint64_t n = 0;
        stop = StopLimit;
        while (n < limit)
        {
            if (pc == 0x1FFFFF00u || pc == 0x1FFFFF04u)
            {
                stop = StopStep;
                break;
            }
            const uint32_t iphys = pc & 0x1FFFFFFFu;
            if (iphys >= ramSize || (iphys & 3u) != 0u)
            {
                stop = StopStep;
                break;
            }
            if (hooks.test(iphys))
            {
                stop = StopHook;
                break;
            }
            uint32_t instruction;
            std::memcpy(&instruction, ram + iphys, 4);
            if (instruction == 0x03E00008u)
            {
                uint32_t delay = 0x24000000u;
                if (iphys + 8u <= ramSize)
                    std::memcpy(&delay, ram + iphys + 4u, 4);
                if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u)
                {
                    stop = StopStep;
                    break;
                }
            }

            const uint32_t opcode = instruction >> 26u;
            const uint32_t rs = (instruction >> 21u) & 31u;
            const uint32_t rt = (instruction >> 16u) & 31u;
            const uint32_t rd = (instruction >> 11u) & 31u;
            const uint32_t sa = (instruction >> 6u) & 31u;
            const uint32_t imm = instruction & 0xFFFFu;
            const int32_t simm = static_cast<int16_t>(imm);
            const uint32_t nextPc = pc + 4u;

            uint32_t writtenReg = 0u;
            bool scheduledLoad = false;
            uint32_t scheduledReg = 0u, scheduledValue = 0u;
            bool newBranch = false;
            uint32_t newBranchTarget = 0u;
            bool refused = false;

#define IOP2_WRITE(reg, value)                                                                                           \
    do                                                                                                                   \
    {                                                                                                                    \
        const uint32_t r_ = (reg);                                                                                       \
        const uint32_t v_ = (value);                                                                                     \
        if (r_ != 0u)                                                                                                    \
        {                                                                                                                \
            g[r_] = v_;                                                                                                  \
            writtenReg = r_;                                                                                             \
        }                                                                                                                \
    } while (0)
#define IOP2_LOAD(reg, value)                                                                                            \
    do                                                                                                                   \
    {                                                                                                                    \
        const uint32_t r_ = (reg);                                                                                       \
        if (r_ != 0u)                                                                                                    \
        {                                                                                                                \
            scheduledLoad = true;                                                                                        \
            scheduledReg = r_;                                                                                           \
            scheduledValue = (value);                                                                                    \
        }                                                                                                                \
    } while (0)
#define IOP2_UNDO(p)                                                                                                         do                                                                                                                       {                                                                                                                            if constexpr (Log)                                                                                                       {                                                                                                                            UndoEntry &u_ = undo[(*undoCount)++];                                                                                    u_.phys = (p) & ~3u;                                                                                                     std::memcpy(u_.ram, ram + u_.phys, 4);                                                                                   std::memcpy(u_.owned, owned + u_.phys, 4);                                                                           }                                                                                                                    } while (0)
#define IOP2_BRANCH(cond)                                                                                                \
    do                                                                                                                   \
    {                                                                                                                    \
        if (cond)                                                                                                        \
        {                                                                                                                \
            newBranch = true;                                                                                            \
            newBranchTarget = nextPc + (static_cast<uint32_t>(simm) << 2u);                                              \
        }                                                                                                                \
    } while (0)

            const uint32_t address = g[rs] + static_cast<uint32_t>(simm);
            const uint32_t phys = address & 0x1FFFFFFFu;
            const uint32_t alignedPhys = phys & ~3u;

            switch (opcode)
            {
            case 0x00:
                switch (instruction & 63u)
                {
                case 0x00: IOP2_WRITE(rd, g[rt] << sa); break;
                case 0x02: IOP2_WRITE(rd, g[rt] >> sa); break;
                case 0x03: IOP2_WRITE(rd, static_cast<uint32_t>(static_cast<int32_t>(g[rt]) >> sa)); break;
                case 0x04: IOP2_WRITE(rd, g[rt] << (g[rs] & 31u)); break;
                case 0x06: IOP2_WRITE(rd, g[rt] >> (g[rs] & 31u)); break;
                case 0x07: IOP2_WRITE(rd, static_cast<uint32_t>(static_cast<int32_t>(g[rt]) >> (g[rs] & 31u))); break;
                case 0x08:
                    newBranch = true;
                    newBranchTarget = g[rs];
                    break;
                case 0x09:
                    IOP2_WRITE(rd ? rd : 31u, pc + 8u);
                    newBranch = true;
                    newBranchTarget = g[rs]; // after the link write, as in exec (matters when rd == rs)
                    break;
                case 0x10: IOP2_WRITE(rd, hi); break;
                case 0x11: hi = g[rs]; break;
                case 0x12: IOP2_WRITE(rd, lo); break;
                case 0x13: lo = g[rs]; break;
                case 0x18:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) * static_cast<int64_t>(static_cast<int32_t>(g[rt]));
                    lo = static_cast<uint32_t>(result);
                    hi = static_cast<uint32_t>(static_cast<uint64_t>(result) >> 32u);
                    break;
                }
                case 0x19:
                {
                    const uint64_t result = static_cast<uint64_t>(g[rs]) * g[rt];
                    lo = static_cast<uint32_t>(result);
                    hi = static_cast<uint32_t>(result >> 32u);
                    break;
                }
                case 0x1A:
                {
                    const int32_t lhs = static_cast<int32_t>(g[rs]);
                    const int32_t rhs = static_cast<int32_t>(g[rt]);
                    if (rhs == 0)
                    {
                        lo = lhs >= 0 ? 0xFFFFFFFFu : 1u;
                        hi = static_cast<uint32_t>(lhs);
                    }
                    else if (lhs == INT32_MIN && rhs == -1)
                    {
                        lo = static_cast<uint32_t>(lhs);
                        hi = 0u;
                    }
                    else
                    {
                        lo = static_cast<uint32_t>(lhs / rhs);
                        hi = static_cast<uint32_t>(lhs % rhs);
                    }
                    break;
                }
                case 0x1B:
                    if (g[rt] == 0u)
                    {
                        lo = 0xFFFFFFFFu;
                        hi = g[rs];
                    }
                    else
                    {
                        const uint32_t a = g[rs], b = g[rt];
                        lo = a / b;
                        hi = a % b;
                    }
                    break;
                case 0x20:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) + static_cast<int32_t>(g[rt]);
                    if (result > INT32_MAX || result < INT32_MIN)
                    {
                        refused = true;
                        break;
                    }
                    IOP2_WRITE(rd, static_cast<uint32_t>(static_cast<int32_t>(result)));
                    break;
                }
                case 0x21: IOP2_WRITE(rd, g[rs] + g[rt]); break;
                case 0x22:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) - static_cast<int32_t>(g[rt]);
                    if (result > INT32_MAX || result < INT32_MIN)
                    {
                        refused = true;
                        break;
                    }
                    IOP2_WRITE(rd, static_cast<uint32_t>(static_cast<int32_t>(result)));
                    break;
                }
                case 0x23: IOP2_WRITE(rd, g[rs] - g[rt]); break;
                case 0x24: IOP2_WRITE(rd, g[rs] & g[rt]); break;
                case 0x25: IOP2_WRITE(rd, g[rs] | g[rt]); break;
                case 0x26: IOP2_WRITE(rd, g[rs] ^ g[rt]); break;
                case 0x27: IOP2_WRITE(rd, ~(g[rs] | g[rt])); break;
                case 0x2A: IOP2_WRITE(rd, static_cast<int32_t>(g[rs]) < static_cast<int32_t>(g[rt]) ? 1u : 0u); break;
                case 0x2B: IOP2_WRITE(rd, g[rs] < g[rt] ? 1u : 0u); break;
                default:
                    refused = true;
                    break;
                }
                break;
            case 0x01:
                switch (rt)
                {
                case 0x00: IOP2_BRANCH(static_cast<int32_t>(g[rs]) < 0); break;
                case 0x01: IOP2_BRANCH(static_cast<int32_t>(g[rs]) >= 0); break;
                case 0x10:
                    IOP2_WRITE(31u, pc + 8u); // exec writes ra first, then tests (matters when rs == ra)
                    IOP2_BRANCH(static_cast<int32_t>(g[rs]) < 0);
                    break;
                case 0x11:
                    IOP2_WRITE(31u, pc + 8u);
                    IOP2_BRANCH(static_cast<int32_t>(g[rs]) >= 0);
                    break;
                default:
                    refused = true;
                    break;
                }
                break;
            case 0x02:
                newBranch = true;
                newBranchTarget = (nextPc & 0xF0000000u) | ((instruction & 0x03FFFFFFu) << 2u);
                break;
            case 0x03:
                IOP2_WRITE(31u, pc + 8u);
                newBranch = true;
                newBranchTarget = (nextPc & 0xF0000000u) | ((instruction & 0x03FFFFFFu) << 2u);
                break;
            case 0x04: IOP2_BRANCH(g[rs] == g[rt]); break;
            case 0x05: IOP2_BRANCH(g[rs] != g[rt]); break;
            case 0x06: IOP2_BRANCH(static_cast<int32_t>(g[rs]) <= 0); break;
            case 0x07: IOP2_BRANCH(static_cast<int32_t>(g[rs]) > 0); break;
            case 0x08:
            {
                const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) + simm;
                if (result > INT32_MAX || result < INT32_MIN)
                {
                    refused = true;
                    break;
                }
                IOP2_WRITE(rt, static_cast<uint32_t>(static_cast<int32_t>(result)));
                break;
            }
            case 0x09: IOP2_WRITE(rt, g[rs] + static_cast<uint32_t>(simm)); break;
            case 0x0A: IOP2_WRITE(rt, static_cast<int32_t>(g[rs]) < simm ? 1u : 0u); break;
            case 0x0B: IOP2_WRITE(rt, g[rs] < static_cast<uint32_t>(simm) ? 1u : 0u); break;
            case 0x0C: IOP2_WRITE(rt, g[rs] & imm); break;
            case 0x0D: IOP2_WRITE(rt, g[rs] | imm); break;
            case 0x0E: IOP2_WRITE(rt, g[rs] ^ imm); break;
            case 0x0F: IOP2_WRITE(rt, imm << 16u); break;
            case 0x20:
                if (phys >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_LOAD(rt, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(ram[phys]))));
                break;
            case 0x24:
                if (phys >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_LOAD(rt, ram[phys]);
                break;
            case 0x21:
            case 0x25:
            {
                if ((address & 1u) != 0u || phys + 1u >= ramSize)
                {
                    refused = true;
                    break;
                }
                uint16_t v;
                std::memcpy(&v, ram + phys, 2);
                IOP2_LOAD(rt, opcode == 0x21 ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(v))) : v);
                break;
            }
            case 0x22:
            {
                if (alignedPhys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                uint32_t memory;
                std::memcpy(&memory, ram + alignedPhys, 4);
                static constexpr uint32_t masks[4] = {0x00FFFFFFu, 0x0000FFFFu, 0x000000FFu, 0x00000000u};
                static constexpr uint32_t shifts[4] = {24u, 16u, 8u, 0u};
                IOP2_LOAD(rt, (g[rt] & masks[address & 3u]) | (memory << shifts[address & 3u]));
                break;
            }
            case 0x23:
            {
                if ((address & 3u) != 0u || phys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                uint32_t v;
                std::memcpy(&v, ram + phys, 4);
                IOP2_LOAD(rt, v);
                break;
            }
            case 0x26:
            {
                if (alignedPhys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                uint32_t memory;
                std::memcpy(&memory, ram + alignedPhys, 4);
                static constexpr uint32_t masks[4] = {0x00000000u, 0xFF000000u, 0xFFFF0000u, 0xFFFFFF00u};
                static constexpr uint32_t shifts[4] = {0u, 8u, 16u, 24u};
                IOP2_LOAD(rt, (g[rt] & masks[address & 3u]) | (memory >> shifts[address & 3u]));
                break;
            }
            case 0x28:
                if (phys >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_UNDO(phys);
                ram[phys] = static_cast<uint8_t>(g[rt]);
                owned[phys] = 1u;
                break;
            case 0x29:
            {
                if ((address & 1u) != 0u || phys + 1u >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_UNDO(phys);
                const uint16_t v = static_cast<uint16_t>(g[rt]);
                std::memcpy(ram + phys, &v, 2);
                owned[phys] = 1u;
                owned[phys + 1u] = 1u;
                break;
            }
            case 0x2A:
            {
                if (alignedPhys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_UNDO(alignedPhys);
                uint32_t old;
                std::memcpy(&old, ram + alignedPhys, 4);
                const uint32_t value = g[rt];
                uint32_t result = old;
                switch (address & 3u)
                {
                case 0u: result = (old & 0xFFFFFF00u) | (value >> 24u); break;
                case 1u: result = (old & 0xFFFF0000u) | (value >> 16u); break;
                case 2u: result = (old & 0xFF000000u) | (value >> 8u); break;
                case 3u: result = value; break;
                }
                std::memcpy(ram + alignedPhys, &result, 4);
                std::memset(owned + alignedPhys, 1, 4);
                break;
            }
            case 0x2B:
            {
                if ((address & 3u) != 0u || phys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_UNDO(phys);
                const uint32_t v = g[rt];
                std::memcpy(ram + phys, &v, 4);
                std::memset(owned + phys, 1, 4);
                break;
            }
            case 0x2E:
            {
                if (alignedPhys + 3u >= ramSize)
                {
                    refused = true;
                    break;
                }
                IOP2_UNDO(alignedPhys);
                uint32_t old;
                std::memcpy(&old, ram + alignedPhys, 4);
                const uint32_t value = g[rt];
                uint32_t result = old;
                switch (address & 3u)
                {
                case 0u: result = value; break;
                case 1u: result = (old & 0x000000FFu) | (value << 8u); break;
                case 2u: result = (old & 0x0000FFFFu) | (value << 16u); break;
                case 3u: result = (old & 0x00FFFFFFu) | (value << 24u); break;
                }
                std::memcpy(ram + alignedPhys, &result, 4);
                std::memset(owned + alignedPhys, 1, 4);
                break;
            }
            default:
                refused = true;
                break;
            }
#undef IOP2_WRITE
#undef IOP2_LOAD
#undef IOP2_BRANCH
#undef IOP2_UNDO
            if (refused)
            {
                stop = StopStep;
                break;
            }

            g[0] = 0u;
            if (pl)
            {
                if (plr != 0u && plr != writtenReg)
                    g[plr] = plv;
                pl = false;
            }
            if (scheduledLoad)
            {
                pl = true;
                plr = scheduledReg;
                plv = scheduledValue;
            }
            if (bp)
            {
                bp = false;
                pc = bt;
            }
            else
            {
                pc = nextPc;
                bp = newBranch;
                bt = newBranchTarget;
            }
            ++n;
        }
        cpu.pc = pc;
        cpu.branchPending = bp;
        cpu.branchTarget = bt;
        cpu.pendingLoad = pl;
        cpu.pendingLoadReg = plr;
        cpu.pendingLoadValue = plv;
        cpu.hi = hi;
        cpu.lo = lo;
        if (n != 0u)
        {
            cpu.exception = false;
            cpu.yielded = false;
        }
        return n;
    }
}
