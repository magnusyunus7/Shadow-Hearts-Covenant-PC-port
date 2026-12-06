# claude-iopfast: copies claude-ioptrim\src to src\ and adds a lean fast path to the IOP interpreter.
# runCpu() runs batches of plain instructions (ALU, branches, RAM loads/stores) through an inline
# executor; anything unusual (imports via `jr ra`, COP0, syscall/break, overflow, misalignment,
# reserved ops, non-RAM addresses, pending interrupts, sentinels) ends the batch and goes through the
# old step(). Batches stop exactly where the old loop would service DMA interrupts or guest
# callbacks, so the instruction/cycle counts and the order of events are unchanged.
#   PS2X_IOP_FAST=0         off (old interpreter loop)
#   PS2X_IOP_FAST_CHECK=1   run every fast instruction both ways and compare (slow; logs [iop-fast])
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
srcdir = here / 'src'
if srcdir.exists():
    shutil.rmtree(srcdir)
shutil.copytree(here.parent / 'claude-ioptrim' / 'src', srcdir)

s = ''


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:80], s.count(old))
    s = s.replace(old, new)


# --- iop_memory.h: raw RAM / ownership pointers for the fast path ---
p = srcdir / 'emulator' / 'core' / 'iop_memory.h'
s = p.read_text(encoding='utf-8')
sub('''        [[nodiscard]] static bool trimEnabled() noexcept { return s_trim; }''',
    '''        // claude-iopfast: raw RAM and ownership bytes (both RamSize long) for the interpreter fast path.
        [[nodiscard]] uint8_t *fastRamData() noexcept { return m_ram.data(); }
        [[nodiscard]] uint8_t *fastOwnedData() noexcept { return m_owned.data(); }
        [[nodiscard]] static bool trimEnabled() noexcept { return s_trim; }''')
p.write_text(s, encoding='utf-8')

# --- iop_emulator.cpp ---
p = srcdir / 'emulator' / 'iop_emulator.cpp'
s = p.read_text(encoding='utf-8')

FAST = r'''
    // claude-iopfast: inline executor for plain R3000 instructions. Returns false WITHOUT changing
    // anything when the instruction needs the old interpreter. Otherwise it does exactly what
    // IopCpuCore::executeInstruction does (same register write order, load delay, branch delay).
    namespace iopfast
    {
        inline bool envFlag(const char *name, bool def)
        {
            const char *v = std::getenv(name);
            if (!v || !v[0])
                return def;
            return v[0] != '0';
        }
        inline const bool g_check = envFlag("PS2X_IOP_FAST_CHECK", false);
        inline const bool g_on = ps2x::iop::detail::IopMemory::trimEnabled() && envFlag("PS2X_IOP_FAST", true);

        __forceinline bool exec(ps2x::iop::detail::IopCpuState &cpu, uint32_t instruction, uint8_t *ram, uint8_t *owned)
        {
            constexpr uint32_t kRam = ps2x::iop::detail::IopMemory::RamSize;
            const uint32_t pc = cpu.pc;
            const uint32_t opcode = instruction >> 26u;
            const uint32_t rs = (instruction >> 21u) & 31u;
            const uint32_t rt = (instruction >> 16u) & 31u;
            const uint32_t rd = (instruction >> 11u) & 31u;
            const uint32_t sa = (instruction >> 6u) & 31u;
            const uint32_t funct = instruction & 63u;
            const uint32_t imm = instruction & 0xFFFFu;
            const int32_t simm = static_cast<int16_t>(imm);
            const uint32_t nextPc = pc + 4u;
            auto &g = cpu.gpr;

            uint32_t writtenReg = 0u;
            bool scheduledLoad = false;
            uint32_t scheduledReg = 0u;
            uint32_t scheduledValue = 0u;
            bool newBranch = false;
            uint32_t newBranchTarget = 0u;

            auto write = [&](uint32_t reg, uint32_t value)
            {
                if (reg != 0u)
                {
                    g[reg] = value;
                    writtenReg = reg;
                }
            };
            auto load = [&](uint32_t reg, uint32_t value)
            {
                if (reg != 0u)
                {
                    scheduledLoad = true;
                    scheduledReg = reg;
                    scheduledValue = value;
                }
            };
            auto branch = [&](bool condition)
            {
                if (condition)
                {
                    newBranch = true;
                    newBranchTarget = nextPc + (static_cast<uint32_t>(simm) << 2u);
                }
            };
            const uint32_t address = g[rs] + static_cast<uint32_t>(simm);
            const uint32_t phys = address & 0x1FFFFFFFu;
            const uint32_t alignedPhys = phys & ~3u;

            switch (opcode)
            {
            case 0x00:
                switch (funct)
                {
                case 0x00: write(rd, g[rt] << sa); break;
                case 0x02: write(rd, g[rt] >> sa); break;
                case 0x03: write(rd, static_cast<uint32_t>(static_cast<int32_t>(g[rt]) >> sa)); break;
                case 0x04: write(rd, g[rt] << (g[rs] & 31u)); break;
                case 0x06: write(rd, g[rt] >> (g[rs] & 31u)); break;
                case 0x07: write(rd, static_cast<uint32_t>(static_cast<int32_t>(g[rt]) >> (g[rs] & 31u))); break;
                case 0x08:
                    newBranch = true;
                    newBranchTarget = g[rs];
                    break;
                case 0x09:
                    write(rd ? rd : 31u, pc + 8u);
                    newBranch = true;
                    newBranchTarget = g[rs];
                    break;
                case 0x10: write(rd, cpu.hi); break;
                case 0x11: cpu.hi = g[rs]; break;
                case 0x12: write(rd, cpu.lo); break;
                case 0x13: cpu.lo = g[rs]; break;
                case 0x18:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) * static_cast<int64_t>(static_cast<int32_t>(g[rt]));
                    cpu.lo = static_cast<uint32_t>(result);
                    cpu.hi = static_cast<uint32_t>(static_cast<uint64_t>(result) >> 32u);
                    break;
                }
                case 0x19:
                {
                    const uint64_t result = static_cast<uint64_t>(g[rs]) * g[rt];
                    cpu.lo = static_cast<uint32_t>(result);
                    cpu.hi = static_cast<uint32_t>(result >> 32u);
                    break;
                }
                case 0x1A:
                {
                    const int32_t lhs = static_cast<int32_t>(g[rs]);
                    const int32_t rhs = static_cast<int32_t>(g[rt]);
                    if (rhs == 0)
                    {
                        cpu.lo = lhs >= 0 ? 0xFFFFFFFFu : 1u;
                        cpu.hi = static_cast<uint32_t>(lhs);
                    }
                    else if (lhs == INT32_MIN && rhs == -1)
                    {
                        cpu.lo = static_cast<uint32_t>(lhs);
                        cpu.hi = 0u;
                    }
                    else
                    {
                        cpu.lo = static_cast<uint32_t>(lhs / rhs);
                        cpu.hi = static_cast<uint32_t>(lhs % rhs);
                    }
                    break;
                }
                case 0x1B:
                    if (g[rt] == 0u)
                    {
                        cpu.lo = 0xFFFFFFFFu;
                        cpu.hi = g[rs];
                    }
                    else
                    {
                        const uint32_t a = g[rs], b = g[rt];
                        cpu.lo = a / b;
                        cpu.hi = a % b;
                    }
                    break;
                case 0x20:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) + static_cast<int32_t>(g[rt]);
                    if (result > INT32_MAX || result < INT32_MIN)
                        return false;
                    write(rd, static_cast<uint32_t>(static_cast<int32_t>(result)));
                    break;
                }
                case 0x21: write(rd, g[rs] + g[rt]); break;
                case 0x22:
                {
                    const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) - static_cast<int32_t>(g[rt]);
                    if (result > INT32_MAX || result < INT32_MIN)
                        return false;
                    write(rd, static_cast<uint32_t>(static_cast<int32_t>(result)));
                    break;
                }
                case 0x23: write(rd, g[rs] - g[rt]); break;
                case 0x24: write(rd, g[rs] & g[rt]); break;
                case 0x25: write(rd, g[rs] | g[rt]); break;
                case 0x26: write(rd, g[rs] ^ g[rt]); break;
                case 0x27: write(rd, ~(g[rs] | g[rt])); break;
                case 0x2A: write(rd, static_cast<int32_t>(g[rs]) < static_cast<int32_t>(g[rt]) ? 1u : 0u); break;
                case 0x2B: write(rd, g[rs] < g[rt] ? 1u : 0u); break;
                default:
                    return false;
                }
                break;
            case 0x01:
                switch (rt)
                {
                case 0x00: branch(static_cast<int32_t>(g[rs]) < 0); break;
                case 0x01: branch(static_cast<int32_t>(g[rs]) >= 0); break;
                case 0x10:
                    write(31u, pc + 8u);
                    branch(static_cast<int32_t>(g[rs]) < 0);
                    break;
                case 0x11:
                    write(31u, pc + 8u);
                    branch(static_cast<int32_t>(g[rs]) >= 0);
                    break;
                default:
                    return false;
                }
                break;
            case 0x02:
                newBranch = true;
                newBranchTarget = (nextPc & 0xF0000000u) | ((instruction & 0x03FFFFFFu) << 2u);
                break;
            case 0x03:
                write(31u, pc + 8u);
                newBranch = true;
                newBranchTarget = (nextPc & 0xF0000000u) | ((instruction & 0x03FFFFFFu) << 2u);
                break;
            case 0x04: branch(g[rs] == g[rt]); break;
            case 0x05: branch(g[rs] != g[rt]); break;
            case 0x06: branch(static_cast<int32_t>(g[rs]) <= 0); break;
            case 0x07: branch(static_cast<int32_t>(g[rs]) > 0); break;
            case 0x08:
            {
                const int64_t result = static_cast<int64_t>(static_cast<int32_t>(g[rs])) + simm;
                if (result > INT32_MAX || result < INT32_MIN)
                    return false;
                write(rt, static_cast<uint32_t>(static_cast<int32_t>(result)));
                break;
            }
            case 0x09: write(rt, g[rs] + static_cast<uint32_t>(simm)); break;
            case 0x0A: write(rt, static_cast<int32_t>(g[rs]) < simm ? 1u : 0u); break;
            case 0x0B: write(rt, g[rs] < static_cast<uint32_t>(simm) ? 1u : 0u); break;
            case 0x0C: write(rt, g[rs] & imm); break;
            case 0x0D: write(rt, g[rs] | imm); break;
            case 0x0E: write(rt, g[rs] ^ imm); break;
            case 0x0F: write(rt, imm << 16u); break;
            case 0x20:
                if (phys >= kRam)
                    return false;
                load(rt, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(ram[phys]))));
                break;
            case 0x24:
                if (phys >= kRam)
                    return false;
                load(rt, ram[phys]);
                break;
            case 0x21:
            case 0x25:
            {
                if ((address & 1u) != 0u || phys + 1u >= kRam)
                    return false;
                uint16_t v;
                std::memcpy(&v, ram + phys, 2);
                load(rt, opcode == 0x21 ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(v))) : v);
                break;
            }
            case 0x22:
            {
                if (alignedPhys + 3u >= kRam)
                    return false;
                uint32_t memory;
                std::memcpy(&memory, ram + alignedPhys, 4);
                static constexpr uint32_t masks[4] = {0x00FFFFFFu, 0x0000FFFFu, 0x000000FFu, 0x00000000u};
                static constexpr uint32_t shifts[4] = {24u, 16u, 8u, 0u};
                load(rt, (g[rt] & masks[address & 3u]) | (memory << shifts[address & 3u]));
                break;
            }
            case 0x23:
            {
                if ((address & 3u) != 0u || phys + 3u >= kRam)
                    return false;
                uint32_t v;
                std::memcpy(&v, ram + phys, 4);
                load(rt, v);
                break;
            }
            case 0x26:
            {
                if (alignedPhys + 3u >= kRam)
                    return false;
                uint32_t memory;
                std::memcpy(&memory, ram + alignedPhys, 4);
                static constexpr uint32_t masks[4] = {0x00000000u, 0xFF000000u, 0xFFFF0000u, 0xFFFFFF00u};
                static constexpr uint32_t shifts[4] = {0u, 8u, 16u, 24u};
                load(rt, (g[rt] & masks[address & 3u]) | (memory >> shifts[address & 3u]));
                break;
            }
            case 0x28:
                if (phys >= kRam)
                    return false;
                ram[phys] = static_cast<uint8_t>(g[rt]);
                owned[phys] = 1u;
                break;
            case 0x29:
            {
                if ((address & 1u) != 0u || phys + 1u >= kRam)
                    return false;
                const uint16_t v = static_cast<uint16_t>(g[rt]);
                std::memcpy(ram + phys, &v, 2);
                owned[phys] = 1u;
                owned[phys + 1u] = 1u;
                break;
            }
            case 0x2A:
            {
                if (alignedPhys + 3u >= kRam)
                    return false;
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
                if ((address & 3u) != 0u || phys + 3u >= kRam)
                    return false;
                const uint32_t v = g[rt];
                std::memcpy(ram + phys, &v, 4);
                std::memset(owned + phys, 1, 4);
                break;
            }
            case 0x2E:
            {
                if (alignedPhys + 3u >= kRam)
                    return false;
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
                return false;
            }

            const bool wasDelaySlot = cpu.branchPending;
            cpu.branchPending = false;
            cpu.exception = false;
            cpu.yielded = false;
            g[0] = 0u;
            if (cpu.pendingLoad)
            {
                if (cpu.pendingLoadReg != 0u && cpu.pendingLoadReg != writtenReg)
                    g[cpu.pendingLoadReg] = cpu.pendingLoadValue;
                cpu.pendingLoad = false;
            }
            if (scheduledLoad)
            {
                cpu.pendingLoad = true;
                cpu.pendingLoadReg = scheduledReg;
                cpu.pendingLoadValue = scheduledValue;
            }
            g[0] = 0u;
            if (wasDelaySlot)
            {
                cpu.pc = cpu.branchTarget;
            }
            else
            {
                cpu.pc = nextPc;
                cpu.branchPending = newBranch;
                cpu.branchTarget = newBranchTarget;
            }
            return true;
        }

        inline bool sameState(const ps2x::iop::detail::IopCpuState &a, const ps2x::iop::detail::IopCpuState &b)
        {
            return a.gpr == b.gpr && a.hi == b.hi && a.lo == b.lo && a.pc == b.pc && a.cop0 == b.cop0 &&
                   a.pendingLoadReg == b.pendingLoadReg && a.pendingLoadValue == b.pendingLoadValue &&
                   a.pendingLoad == b.pendingLoad && a.branchPending == b.branchPending &&
                   a.branchTarget == b.branchTarget && a.stopped == b.stopped && a.yielded == b.yielded &&
                   a.exception == b.exception;
        }

        struct CheckStats
        {
            uint64_t checked = 0;
            uint64_t mismatches = 0;
            uint64_t dirtyRefusals = 0;
        };
        inline CheckStats g_stats;
    }

'''

sub('''    class IopEmulator::Impl final : public IopGuestExecutor
    {''', FAST + '''    class IopEmulator::Impl final : public IopGuestExecutor
    {''')

BATCH = r'''        // claude-iopfast: check mode. Runs the instruction through the fast path, then again through
        // the old executeInstruction from the same state, and compares registers, RAM and ownership.
        bool fastExecChecked(CpuState &cpu, uint32_t instruction, uint8_t *ram, uint8_t *owned)
        {
            iopfast::CheckStats &st = iopfast::g_stats;
            const CpuState before = cpu;
            const uint32_t opcode = instruction >> 26u;
            const uint32_t rs = (instruction >> 21u) & 31u;
            const uint32_t simm = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(instruction & 0xFFFFu)));
            const uint32_t sp = ((cpu.gpr[rs] + simm) & 0x1FFFFFFFu) & ~3u;
            const bool snap = (opcode == 0x28 || opcode == 0x29 || opcode == 0x2A || opcode == 0x2B || opcode == 0x2E) &&
                              sp + 3u < kRamSize;
            uint8_t r0[4] = {}, o0[4] = {}, r1[4] = {}, o1[4] = {}, r2[4] = {}, o2[4] = {};
            if (snap)
            {
                std::memcpy(r0, ram + sp, 4);
                std::memcpy(o0, owned + sp, 4);
            }
            if (!iopfast::exec(cpu, instruction, ram, owned))
            {
                bool clean = iopfast::sameState(cpu, before);
                if (snap)
                    clean = clean && std::memcmp(r0, ram + sp, 4) == 0 && std::memcmp(o0, owned + sp, 4) == 0;
                if (!clean && st.dirtyRefusals++ < 20u)
                    std::fprintf(stderr, "[iop-fast] REFUSAL CHANGED STATE pc=%08x ins=%08x\n", before.pc, instruction);
                return false;
            }
            const CpuState fast = cpu;
            if (snap)
            {
                std::memcpy(r1, ram + sp, 4);
                std::memcpy(o1, owned + sp, 4);
                std::memcpy(ram + sp, r0, 4);
                std::memcpy(owned + sp, o0, 4);
            }
            cpu = before;
            (void)cpuCore.executeInstruction(cpu);
            bool same = iopfast::sameState(cpu, fast);
            if (snap)
            {
                std::memcpy(r2, ram + sp, 4);
                std::memcpy(o2, owned + sp, 4);
                same = same && std::memcmp(r1, r2, 4) == 0 && std::memcmp(o1, o2, 4) == 0;
            }
            ++st.checked;
            if (!same && st.mismatches++ < 40u)
            {
                std::fprintf(stderr, "[iop-fast] MISMATCH pc=%08x ins=%08x fastpc=%08x oldpc=%08x\n",
                             before.pc, instruction, fast.pc, cpu.pc);
                for (int r = 0; r < 32; ++r)
                    if (cpu.gpr[r] != fast.gpr[r])
                        std::fprintf(stderr, "[iop-fast]   r%d fast=%08x old=%08x\n", r, fast.gpr[r], cpu.gpr[r]);
            }
            if ((st.checked & ((1ull << 24) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-fast] checked %llu instructions, %llu mismatches, %llu dirty refusals\n",
                             static_cast<unsigned long long>(st.checked), static_cast<unsigned long long>(st.mismatches),
                             static_cast<unsigned long long>(st.dirtyRefusals));
            return true;
        }

        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
        // must handle. Returns how many ran (counted in totalInstructions/totalCycles like step()).
        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {
            uint8_t *const ram = memory.fastRamData();
            uint8_t *const owned = memory.fastOwnedData();
            uint64_t n = 0;
            while (n < limit)
            {
                const uint32_t pc = cpu.pc;
                if (pc == kThreadReturnSentinel || pc == kCallReturnSentinel)
                    break;
                const uint32_t phys = pc & 0x1FFFFFFFu;
                if (phys >= kRamSize || (phys & 3u) != 0u)
                    break;
                const uint32_t status = cpu.cop0[12];
                if ((status & 3u) == 1u && memory.interruptControl() != 0u &&
                    (memory.interruptStatus() & memory.interruptMask()) != 0u)
                    break;
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                    break;
                if (iopfast::g_check ? !fastExecChecked(cpu, instruction, ram, owned)
                                     : !iopfast::exec(cpu, instruction, ram, owned))
                    break;
                ++n;
            }
            totalInstructions += n;
            totalCycles += n;
            return n;
        }

        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)
        {
            CpuState *previous = activeCpu;
            activeCpu = &cpu;
            const uint64_t start = totalInstructions;
            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
                bool ranFast = false;
                if (iopfast::g_on && !memory.hasDmaEvent())
                {
                    // Stop the batch exactly where the old loop would service something.
                    uint64_t limit = instructionBudget - (totalInstructions - start);
                    bool ok = true;
                    if (!servicingDmaInterrupts)
                        for (const auto &entry : pendingDmaInterrupts)
                        {
                            if (entry.second <= totalCycles)
                                ok = false;
                            else
                                limit = std::min<uint64_t>(limit, entry.second - totalCycles);
                        }
                    if (ok && !servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                    {
                        const uint64_t due = pendingGuestCallbacks.begin()->first;
                        if (due <= totalCycles)
                            ok = false;
                        else
                            limit = std::min<uint64_t>(limit, due - totalCycles);
                    }
                    if (ok)
                        ranFast = fastBatch(cpu, limit) != 0u;
                }
                if (!ranFast && !step(cpu))
                    break;
                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles))
                    servicePendingGuestCallbacks();
            }
            activeCpu = previous;
            return static_cast<uint32_t>(totalInstructions - start);
        }
'''

sub('''        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)
        {
            CpuState *previous = activeCpu;
            activeCpu = &cpu;
            const uint64_t start = totalInstructions;
            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
                if (!step(cpu))
                    break;
                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles))
                    servicePendingGuestCallbacks();
            }
            activeCpu = previous;
            return static_cast<uint32_t>(totalInstructions - start);
        }
''', BATCH)

# Error path of step() out of line, so step() keeps a small frame.
sub('''            if (physicalAddress(cpu.pc) >= kRamSize)
            {
                std::ostringstream out;
                out << "[IOP] execution outside RAM pc=0x" << std::hex << cpu.pc;
                log(LogLevel::Error, out.str());
                cpu.stopped = true;
                return false;
            }''', '''            if (physicalAddress(cpu.pc) >= kRamSize)
                return stopOutsideRam(cpu);''')
sub('''        bool step(CpuState &cpu)
        {''', '''        __declspec(noinline) bool stopOutsideRam(CpuState &cpu)
        {
            std::ostringstream out;
            out << "[IOP] execution outside RAM pc=0x" << std::hex << cpu.pc;
            log(LogLevel::Error, out.str());
            cpu.stopped = true;
            return false;
        }

        bool step(CpuState &cpu)
        {''')

for inc in ('#include <cstdio>', '#include <cstring>', '#include <cstdint>', '#include <climits>'):
    if inc not in s:
        first = s.index('#include')
        s = s[:first] + inc + '\n' + s[first:]
p.write_text(s, encoding='utf-8')
print('patched', p)
