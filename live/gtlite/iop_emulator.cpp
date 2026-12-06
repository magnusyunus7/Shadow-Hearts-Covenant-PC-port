#include <climits>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include "iop_call_diag.h"
#include <cstdlib>
#include "core/iop_spu2.h"
#include "iop_emulator.h"
#include "ps2x/iop/sif_diag.h"
#include <map>
#include <utility>
#include "imports/iop_cdvd.h"
#include "core/iop_cpu.h"
#include "imports/iop_heaplib.h"
#include "imports/iop_imports.h"
#include "imports/iop_intrman.h"
#include "imports/iop_ioman.h"
#include "core/iop_kernel.h"
#include "imports/iop_loadcore.h"
#include "core/iop_memory.h"
#include "services/iop_module_loader.h"
#include "services/iop_rpc.h"
#include "imports/iop_stdio.h"
#include "imports/iop_sysclib.h"
#include "imports/iop_sysmem.h"
#include "imports/iop_timrman.h"
#include "imports/iop_vblank.h"
#include "iop_emulator_const.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <utility>

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint32_t kRamSize = IopMemory::RamSize;
        constexpr uint32_t kKernelHeapBase = IopMemory::HeapBase;
        constexpr uint32_t kKernelHeapLimit = IopMemory::HeapLimit;
        constexpr uint32_t kCallStackBase = kKernelHeapLimit;
        constexpr uint32_t kCallStackLimit = 0x001FFF00u;
        constexpr uint32_t kCallStackSize = 0x2000u;
        constexpr uint32_t kCallStackCapacity = (kCallStackLimit - kCallStackBase) / kCallStackSize;
        constexpr uint64_t kCdvdCompletionCycles = 128u;

        uint32_t physicalAddress(uint32_t address)
        {
            return IopMemory::physicalAddress(address);
        }

        int32_t sign16(uint32_t value)
        {
            return static_cast<int16_t>(value & 0xFFFFu);
        }

        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            if (lhs.size() != rhs.size())
                return false;
            for (size_t i = 0; i < lhs.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
                    std::tolower(static_cast<unsigned char>(rhs[i])))
                    return false;
            }
            return true;
        }

    }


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

    class IopEmulator::Impl final : public IopGuestExecutor
    {
    public:
        using CpuState = IopCpuState;

        struct Module
        {
            int id = 0;
            std::string path;
            std::string name;
            uint32_t base = 0;
            uint32_t size = 0;
            uint32_t entry = 0;
            uint32_t gp = 0;
            bool resident = false;
        };

        struct GuestCallback
        {
            uint32_t function = 0;
            uint32_t gp = 0;
        };

        struct ScheduledGuestCallback
        {
            uint32_t function = 0u;
            uint32_t gp = 0u;
            uint32_t argument = 0u;
            // thbase SetAlarm/iSetAlarm: a non-zero handler return re-arms the alarm after that
            // many system-clock ticks (IOP cycles), and CancelAlarm can remove it.
            bool alarm = false;
        };

        explicit Impl(IopHost &hostRef)
            : host(hostRef),
              sysmem(host, memory),
              kernel(memory),
              cdvd(host, memory, kernel),
              vblank(kernel),
              rpc(host, memory, kernel),
              sysclib(memory),
              stdio(host, memory),
              heaplib(memory),
              intrman(memory),
              timrman(),
              ioman(memory),
              cpuCore(memory),
              imports(memory),
              loadcore(memory, imports)
        {
            reset();
        }

        void reset()
        {
            memory.reset();
            kernel.reset();
            modules.clear();
            imports.reset();
            rpc.reset();
            cdvd.reset();
            intrman.reset();
            timrman.reset();
            ioman.reset();
            pendingDmaInterrupts.clear();
            pendingGuestCallbacks.clear();
            nextModuleId = 1;
            moduleCursor = kModuleLoadBase;
            totalCycles = 0;
            totalInstructions = 0;
            eeCycleCarry = 0;
            activeCpu = nullptr;
            lastError.clear();
            servicingDmaInterrupts = false;
            servicingGuestCallbacks = false;
            callDepth = 0u;
            secrMcCommandHandler = {};
            secrMcDevIdHandler = {};
            checkKelfPathCallback = {};
        }

        uint8_t read8(uint32_t address) const
        {
            return memory.read8(address);
        }

        uint16_t read16(uint32_t address) const
        {
            return memory.read16(address);
        }

        uint32_t read32(uint32_t address) const
        {
            return memory.read32(address);
        }

        void write8(uint32_t address, uint8_t value)
        {
            memory.write8(address, value);
            schedulePendingDma();
        }

        void write16(uint32_t address, uint16_t value)
        {
            memory.write16(address, value);
            schedulePendingDma();
        }

        void write32(uint32_t address, uint32_t value)
        {
            memory.write32(address, value);
            schedulePendingDma();
        }

        void schedulePendingDma()
        {
            if (const auto cancelled = memory.takeDmaCancel())
                pendingDmaInterrupts.erase(*cancelled);
            if (const auto dma = memory.takeDmaStart())
                pendingDmaInterrupts[dma->irq] = totalCycles + dma->delayCycles;
        }

        bool readRam(uint32_t address, void *destination, size_t size) const
        {
            return memory.readRam(address, destination, size);
        }

        bool writeRam(uint32_t address, const void *source, size_t size)
        {
            return memory.writeRam(address, source, size);
        }

        bool zeroRam(uint32_t address, size_t size)
        {
            return memory.zeroRam(address, size);
        }

        bool isHardwareAddress(uint32_t phys) const
        {
            return memory.isHardwareAddress(phys);
        }

        uint32_t allocate(uint32_t size, uint32_t alignment = 16u, std::optional<uint32_t> fixed = std::nullopt)
        {
            return memory.allocate(size, alignment, fixed);
        }

        bool freeAllocation(uint32_t address)
        {
            return memory.freeAllocation(address);
        }

        void log(LogLevel level, std::string_view text)
        {
            host.log(level, text);
        }

        bool checkInterrupt(CpuState &cpu)
        {
            const uint32_t status = cpu.cop0[12];
            if ((status & 1u) == 0u)
                return false;
            if ((status & 0x2u) != 0u)
                return false;
            const bool pending = memory.interruptControl() != 0u && (memory.interruptStatus() & memory.interruptMask()) != 0u;
            if (!pending)
                return false;
            cpu.cop0[13] |= 0x400u;
            cpuCore.raiseException(cpu, 0u, cpu.pc, false);
            return true;
        }

        enum class ImportDisposition
        {
            Handled,
            JumpToGuest,
            Missing,
        };

        ImportDisposition dispatchImport(const IopImportCall &call, CpuState &cpu)
        {
            if (!ps2x::iop::sifDiagEnabled())
                return dispatchImportInner(call, cpu);
            const uint32_t ra = cpu.gpr[31], a0 = cpu.gpr[4], a1 = cpu.gpr[5], a2 = cpu.gpr[6], a3 = cpu.gpr[7];
            const ImportDisposition result = dispatchImportInner(call, cpu);
            static std::map<std::pair<std::string, uint16_t>, int> seen;
            static const char *watched[] = {"libsd", "cdvdman", "thbase", "threadman", "thsemap", "thevent", "sifman", "ioman", "intrman", "sysmem"};
            bool watch = result == ImportDisposition::Missing;
            for (const char *w : watched)
                watch = watch || iequals(call.library, w);
            if (watch && ++seen[{call.library, call.ordinal}] <= 6)
                ps2x::iop::sifDiag("IOP import %s#%u ra=0x%x a0=0x%x a1=0x%x a2=0x%x a3=0x%x -> v0=0x%x%s",
                                   call.library.c_str(), call.ordinal, ra, a0, a1, a2, a3, cpu.gpr[2],
                                   result == ImportDisposition::Missing ? " MISSING" : "");
            return result;
        }

        ImportDisposition dispatchImportInner(const IopImportCall &call, CpuState &cpu)
        {
            const uint32_t a0 = cpu.gpr[4];
            auto setV0 = [&](uint32_t value)
            {
                cpu.gpr[2] = value;
            };

            if (iequals(call.library, "sysmem") && sysmem.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (iequals(call.library, "cdvdman") && cdvd.dispatchImport(call.ordinal, cpu))
            {
                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    pendingGuestCallbacks.emplace(
                        totalCycles + kCdvdCompletionCycles,
                        ScheduledGuestCallback{
                            callback->address,
                            callback->gp,
                            callback->reason,
                        });
                }
                return ImportDisposition::Handled;
            }

            if (iequals(call.library, "loadcore") && loadcore.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (iequals(call.library, "sifman") && call.ordinal == 32u)
            {
                // sceSifSetDmaIntr(transfers, count, callback, arg): the sceSifSetDma (#7) transfer
                // plus a completion callback, delivered like the SIF DMA-end interrupt.
                const uint32_t callbackFn = cpu.gpr[6];
                const uint32_t callbackArg = cpu.gpr[7];
                const uint32_t gp = cpu.gpr[28];
                (void)rpc.dispatchSifManImport(7u, cpu);
                const uint32_t dmaId = cpu.gpr[2];
                if (dmaId != 0u && callbackFn != 0u)
                {
                    ScheduledGuestCallback done;
                    done.function = callbackFn;
                    done.argument = callbackArg;
                    done.gp = gp;
                    pendingGuestCallbacks.emplace(totalCycles + 64u, done);
                }
                return ImportDisposition::Handled;
            }
            if ((iequals(call.library, "thbase") || iequals(call.library, "threadman")) &&
                call.ordinal >= 35u && call.ordinal <= 38u)
            {
                if (call.ordinal <= 36u) // SetAlarm / iSetAlarm(const iop_sys_clock_t *clock, handler, common)
                {
                    const uint64_t ticks = static_cast<uint64_t>(memory.read32(cpu.gpr[4])) |
                                           (static_cast<uint64_t>(memory.read32(cpu.gpr[4] + 4u)) << 32u);
                    ScheduledGuestCallback alarm;
                    alarm.function = cpu.gpr[5];
                    alarm.argument = cpu.gpr[6];
                    alarm.gp = cpu.gpr[28];
                    alarm.alarm = true;
                    pendingGuestCallbacks.emplace(totalCycles + std::max<uint64_t>(ticks, 1u), alarm);
                    setV0(0u);
                }
                else // CancelAlarm / iCancelAlarm(handler, common)
                {
                    bool found = false;
                    for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
                    {
                        if (it->second.alarm && it->second.function == cpu.gpr[4] && it->second.argument == cpu.gpr[5])
                        {
                            it = pendingGuestCallbacks.erase(it);
                            found = true;
                        }
                        else
                            ++it;
                    }
                    setV0(found ? 0u : static_cast<uint32_t>(-151)); // KE_NOTFOUND_HANDLER
                }
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "thbase") || iequals(call.library, "threadman"))
            {
                return kernel.dispatchThreadImport(call.ordinal, cpu, totalCycles)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thsemap"))
            {
                return kernel.dispatchSemaphoreImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thevent"))
            {
                return kernel.dispatchEventImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "sifcmd"))
            {
                return rpc.dispatchSifCmdImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "intrman") && intrman.dispatchImport(call.ordinal, cpu, *this))
                return ImportDisposition::Handled;
            if (iequals(call.library, "secrman"))
            {
                switch (call.ordinal)
                {
                case 4: // SecrSetMcCommandHandler
                    secrMcCommandHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                case 5: // SecrSetMcDevIDHandler
                    secrMcDevIdHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                default:
                    break;
                }
            }
            if (iequals(call.library, "modload") && call.ordinal == 13u)
            {
                checkKelfPathCallback = {a0, cpu.gpr[28]};
                setV0(0);
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "ioman") && ioman.dispatchImport(call.ordinal, cpu, *this))
                return ImportDisposition::Handled;
            if (iequals(call.library, "sifman"))
            {
                return rpc.dispatchSifManImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "vblank") && vblank.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "timrman") && timrman.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "dmacman"))
            {
                setV0(0);
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "stdio") && stdio.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (iequals(call.library, "sysclib"))
            {
                return sysclib.dispatchImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "heaplib") && heaplib.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            const uint32_t target = imports.resolve(call.library, call.ordinal, call.version);
            if (target != 0u)
            {
                cpu.pc = target;
                cpu.branchPending = false;
                return ImportDisposition::JumpToGuest;
            }

            std::ostringstream out;
            out << "[IOP] unhandled import " << call.library << ':' << call.ordinal
                << " version=0x" << std::hex << call.version << " pc=0x" << cpu.pc;
            log(LogLevel::Warning, out.str());
            setV0(0);
            return ImportDisposition::Missing;
        }

        __declspec(noinline) bool stopOutsideRam(CpuState &cpu)
        {
            std::ostringstream out;
            out << "[IOP] execution outside RAM pc=0x" << std::hex << cpu.pc;
            log(LogLevel::Error, out.str());
            cpu.stopped = true;
            return false;
        }

        bool step(CpuState &cpu)
        {
            if (cpu.stopped)
                return false;
            if (cpu.pc == kThreadReturnSentinel || cpu.pc == kCallReturnSentinel)
            {
                cpu.stopped = true;
                return false;
            }
            if (physicalAddress(cpu.pc) >= kRamSize)
                return stopOutsideRam(cpu);
            if (checkInterrupt(cpu))
                return true;

            const bool maybeImport = !IopMemory::trimEnabled() || memory.fetch32(cpu.pc) == 0x03E00008u;
            if (const auto import = maybeImport ? imports.decode(cpu.pc) : std::nullopt)
            {
                const ImportDisposition disposition = dispatchImport(*import, cpu);
                ++totalInstructions;
                ++totalCycles;
                if (disposition == ImportDisposition::JumpToGuest)
                    return true;
                cpu.pc = cpu.gpr[31];
                cpu.branchPending = false;
                return !cpu.stopped;
            }

            const bool running = cpuCore.executeInstruction(cpu);
            if (!IopMemory::trimEnabled() || memory.hasDmaEvent())
                schedulePendingDma();
            ++totalInstructions;
            ++totalCycles;
            return running;
        }

        // claude-iopfast: check mode. Runs the instruction through the fast path, then again through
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

        uint32_t callFunction(uint32_t address,
                              uint32_t a0,
                              uint32_t a1,
                              uint32_t a2,
                              uint32_t a3,
                              uint32_t gp,
                              uint32_t budget = kMaxCallInstructions)
        {
            struct CallDepthGuard
            {
                uint32_t &depth;
                ~CallDepthGuard() { --depth; }
            };

            const uint32_t depth = callDepth++;
            const CallDepthGuard depthGuard{callDepth};
            CpuState cpu{};
            cpu.pc = address;
            cpu.gpr[4] = a0;
            cpu.gpr[5] = a1;
            cpu.gpr[6] = a2;
            cpu.gpr[7] = a3;
            cpu.gpr[28] = gp;
            if (depth < kCallStackCapacity)
            {
                const uint32_t stackTop = kCallStackLimit - depth * kCallStackSize;
                cpu.gpr[29] = stackTop - 32u;
            }
            else if (activeCpu && activeCpu->gpr[29] > kCallStackBase + kStackGuardBytes)
            {
                // Extremely deep re-entrancy borrows unused space below the
                // suspended caller's live frame. Stack growth remains away
                // from the caller, so its saved registers stay intact.
                cpu.gpr[29] = (activeCpu->gpr[29] - kStackGuardBytes) & ~15u;
            }
            else
            {
                cpu.gpr[29] = kCallStackBase - 32u;
            }
            cpu.gpr[31] = kCallReturnSentinel;
            const uint32_t used = runCpu(cpu, budget);
            g_lastCallReturned = cpu.stopped && cpu.pc == kCallReturnSentinel;
            g_lastCallYielded = cpu.yielded;
            g_lastCallPc = cpu.pc;
            g_lastCallInstructions = used;
            return cpu.gpr[2];
        }

        uint32_t executeGuestFunction(uint32_t address,
                                      uint32_t a0,
                                      uint32_t a1,
                                      uint32_t a2,
                                      uint32_t a3,
                                      uint32_t gp) override
        {
            return callFunction(address, a0, a1, a2, a3, gp);
        }

        uint32_t executeGuestFunctionWithBudget(uint32_t address,
                                                uint32_t a0,
                                                uint32_t a1,
                                                uint32_t a2,
                                                uint32_t a3,
                                                uint32_t gp,
                                                uint32_t instructionBudget) override
        {
            return callFunction(address, a0, a1, a2, a3, gp, instructionBudget);
        }

        // Not that good to use exception handling for control flow but will do for now
        void servicePendingDmaInterrupts()
        {
            if (servicingDmaInterrupts || pendingDmaInterrupts.empty())
                return;

            servicingDmaInterrupts = true;

            std::vector<int> completed;
            for (auto it = pendingDmaInterrupts.begin(); it != pendingDmaInterrupts.end();)
            {
                if (it->second > totalCycles)
                {
                    ++it;
                    continue;
                }
                completed.push_back(it->first);
                it = pendingDmaInterrupts.erase(it);
            }
            try
            {
                for (const int irq : completed)
                {
                    memory.completeDma(irq);
                    (void)intrman.dispatchInterrupt(irq, *this);
                }
            }
            catch (...)
            {
                servicingDmaInterrupts = false;
                throw;
            }
            servicingDmaInterrupts = false;
        }

        void servicePendingGuestCallbacks()
        {
            if (servicingGuestCallbacks || pendingGuestCallbacks.empty())
                return;

            std::vector<ScheduledGuestCallback> callbacks;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                callbacks.push_back(it->second);
                it = pendingGuestCallbacks.erase(it);
            }
            if (callbacks.empty())
                return;

            servicingGuestCallbacks = true;
            try
            {
                for (const ScheduledGuestCallback &callback : callbacks)
                {
                    if (callback.function != 0u)
                    {
                        const uint32_t rearm = callFunction(callback.function,
                                                            callback.argument,
                                                            0u,
                                                            0u,
                                                            0u,
                                                            callback.gp,
                                                            100000u);
                        if (callback.alarm)
                        {
                            static int alarmDiag = 0;
                            if (++alarmDiag <= 8)
                                ps2x::iop::sifDiag("IOP alarm fired fn=0x%x common=0x%x -> rearm %u", callback.function, callback.argument, rearm);
                            if (rearm != 0u)
                                pendingGuestCallbacks.emplace(totalCycles + rearm, callback);
                        }
                    }
                }
            }
            catch (...)
            {
                servicingGuestCallbacks = false;
                throw;
            }
            servicingGuestCallbacks = false;
        }

        void runCycles(uint64_t cycles) noexcept
        {
            try
            {
                const uint64_t target = totalCycles + cycles;
                // Speed: when the previous call ended with every thread blocked
                // and the next timed event (Delay wake, DMA interrupt, guest
                // callback, timer) at idleUntil, and nothing has touched the IOP
                // since, the loop below would only service nothing and jump to
                // the target. Do that jump directly. Exact: identical result.
                // PS2X_IOP_IDLE_SKIP=0 disables it.
                static const bool idleSkip = []
                {
                    const char *v = std::getenv("PS2X_IOP_IDLE_SKIP");
                    return !(v && v[0] == '0');
                }();
                if (idleSkip && idleEpoch == stateEpoch && totalCycles < idleUntil && target <= idleUntil)
                {
                    totalCycles = target;
                    return;
                }
                while (totalCycles < target)
                {
                    idleEpoch = ~0ull;
                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
                    timrman.serviceDue(totalCycles, *this);
                    IopThread *next = kernel.beginNextReady(totalCycles);
                    if (!next)
                    {
                        // Earliest timed event, unbounded (the original seeded
                        // this with target; min(target, ...) below is the same).
                        uint64_t nextWake = kernel.nextWakeCycle(~0ull);
                        for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
                            nextWake = std::min(nextWake, completionCycle);
                        if (!pendingGuestCallbacks.empty())
                            nextWake = std::min(nextWake, pendingGuestCallbacks.begin()->first);
                        nextWake = timrman.nextEventCycle(nextWake);
                        idleUntil = nextWake;
                        idleEpoch = stateEpoch;
                        totalCycles = std::max(totalCycles + 1u, std::min(target, nextWake));
                        continue;
                    }
                    const uint64_t before = totalCycles;
                    runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                    kernel.endTimeslice(*next, kThreadReturnSentinel);
                    if (totalCycles == before)
                        ++totalCycles;
                }
            }
            catch (...)
            {
                // Runtime scheduling must never throw through EeScheduler::accountCycles().
            }
        }

        ModuleLoadResult loadImage(std::string path, std::span<const uint8_t> image, const void *arguments, uint32_t argumentSize)
        {
            ModuleLoadResult result{true, -1, -1};
            const IopImageLoadResult loaded = IopModuleLoader::load(image, memory, moduleCursor);
            moduleCursor = loaded.nextModuleCursor;
            if (!loaded)
            {
                if (loaded.error == IopImageLoadError::InvalidElf)
                    log(LogLevel::Error, "[IOP] rejected invalid/non-MIPS IRX ELF");
                else if (loaded.error == IopImageLoadError::ArenaExhausted)
                    log(LogLevel::Error, "[IOP] module arena exhausted");
                return result;
            }
            if (!loaded.relocationsComplete)
                log(LogLevel::Warning, "[IOP] one or more IRX relocations were unsupported");

            Module module;
            module.id = nextModuleId++;
            module.path = std::move(path);
            const size_t slash = module.path.find_last_of("/\\:");
            module.name = slash == std::string::npos ? module.path : module.path.substr(slash + 1u);
            module.base = loaded.base;
            module.size = loaded.size;
            module.entry = loaded.entry;
            module.gp = loaded.gp;

            uint32_t args = 0u;
            if (arguments && argumentSize)
            {
                args = allocate(argumentSize + 1u, 16u);
                if (args)
                {
                    writeRam(args, arguments, argumentSize);
                    write8(args + argumentSize, 0u);
                }
            }
            const uint32_t startResult = callFunction(module.entry, argumentSize, args, 0u, 0u, module.gp);
            if (args)
                freeAllocation(args);
            module.resident = startResult == 0u || startResult == 2u;
            result.moduleId = module.id;
            result.startResult = static_cast<int32_t>(startResult);
            modules[module.id] = std::move(module);

            std::ostringstream out;
            out << "[IOP] loaded IRX id=" << result.moduleId
                << " entry=0x" << std::hex << modules[result.moduleId].entry
                << " base=0x" << modules[result.moduleId].base
                << " start=" << std::dec << result.startResult;
            log(LogLevel::Info, out.str());
            return result;
        }

        ModuleLoadResult loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            if (!IopModuleLoader::readWholeHostFile(host, path, image))
            {
                log(LogLevel::Warning, std::string("[IOP] failed to open IRX '") + std::string(path) + "'");
                return {true, -1, -1};
            }
            return loadImage(std::string(path), image, arguments, argumentSize);
        }

        ModuleLoadResult loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            if (!IopModuleLoader::readElfFromGuest(host, guestAddress, image))
                return {true, -1, -1};
            std::ostringstream tag;
            tag << "buffer@0x" << std::hex << guestAddress;
            return loadImage(tag.str(), image, arguments, argumentSize);
        }

        bool stopModule(int32_t moduleId, int32_t *result)
        {
            auto it = modules.find(moduleId);
            if (it == modules.end())
                return false;
            // A removable IRX normally exposes a stop entry through module metadata. We do not guess it; terminate owned execution and release the image cleanly.
            kernel.terminateThreadsInRange(it->second.base, it->second.size);
            rpc.removeServersInRange(it->second.base, it->second.size);
            imports.eraseRange(it->second.base, it->second.size);
            modules.erase(it);
            kernel.cleanupDeadThreads();
            if (result)
                *result = 0;
            return true;
        }

        IopHost &host;
        IopMemory memory;
        IopSysmem sysmem;
        IopKernel kernel;
        IopCdvd cdvd;
        IopVblank vblank;
        IopRpcBridge rpc;
        IopSysclib sysclib;
        IopStdio stdio;
        IopHeaplib heaplib;
        IopIntrman intrman;
        IopTimrman timrman;
        IopIoman ioman;
        IopCpuCore cpuCore;
        IopImportRegistry imports;
        IopLoadcore loadcore;
        std::map<int, Module> modules;
        std::map<int, uint64_t> pendingDmaInterrupts;
        std::multimap<uint64_t, ScheduledGuestCallback> pendingGuestCallbacks;
        uint32_t nextModuleId = 1;
        uint32_t moduleCursor = kModuleLoadBase;
        uint64_t totalCycles = 0;
        uint64_t totalInstructions = 0;
        uint64_t eeCycleCarry = 0;
        // Speed: idle fast path for runCycles (see there). stateEpoch is bumped
        // by every IopEmulator entry point that can change IOP state from the
        // outside; idleUntil is valid only while idleEpoch == stateEpoch.
        uint64_t stateEpoch = 0;
        uint64_t idleEpoch = ~0ull;
        uint64_t idleUntil = 0;
        CpuState *activeCpu = nullptr;
        std::string lastError;
        bool servicingDmaInterrupts = false;
        bool servicingGuestCallbacks = false;
        uint32_t callDepth = 0u;
        GuestCallback secrMcCommandHandler;
        GuestCallback secrMcDevIdHandler;
        GuestCallback checkKelfPathCallback;
    };

    IopEmulator::IopEmulator(IopHost &host)
        : m_impl(std::make_unique<Impl>(host))
    {
    }

    IopEmulator::~IopEmulator() = default;

    void IopEmulator::reset()
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        m_impl->reset();
    }

    ModuleLoadResult IopEmulator::loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->loadModule(path, arguments, argumentSize);
    }

    ModuleLoadResult IopEmulator::loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->loadModuleBuffer(guestAddress, arguments, argumentSize);
    }

    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->stopModule(moduleId, result);
    }

    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        // claude-gtlite: PS2X_SPU2_LOCK_SKIP=0 = always take the SPU2 mutex (old).
        static const bool spu2Lite = []
        {
            const char *v = std::getenv("PS2X_SPU2_LOCK_SKIP");
            return !(v && v[0] == '0');
        }();
        if (spu2Lite)
            spu2().advanceEeCyclesLite(eeCycles); // SPU2 audio follows emulated time
        else
            spu2().advanceEeCycles(eeCycles);
        // Speed: the EE reports elapsed cycles at every recompiled checkpoint,
        // often only a few dozen at a time, and each IOP slice costs a full
        // scheduler pass (DMA/callback/timer service plus two walks over the
        // thread map); in the profile that was ~11% of the game thread.
        // PS2X_IOP_SYNC=<EE cycles> advances the IOP in larger quanta instead
        // (a synchronisation granularity, not hardware behaviour: the IOP may
        // trail the EE by up to one quantum). Default 1 = per-checkpoint
        // stepping as before. Verified: 2048 breaks boot in Shadow Hearts:
        // Covenant (pink screen, as before the early boot fixes), so batching
        // stays opt-in until the cause is understood.
        static const uint64_t quantum = []
        {
            const char *v = std::getenv("PS2X_IOP_SYNC");
            if (v && *v)
            {
                const unsigned long long n = std::strtoull(v, nullptr, 0);
                return static_cast<uint64_t>(n == 0ull ? 1ull : n);
            }
            return static_cast<uint64_t>(1u);
        }();
        const uint64_t total = m_impl->eeCycleCarry + eeCycles;
        if (total < quantum)
        {
            m_impl->eeCycleCarry = total;
            return;
        }
        const uint64_t iopCycles = total / 8u;
        m_impl->eeCycleCarry = total % 8u;
        if (iopCycles)
            m_impl->runCycles(iopCycles);
    }

    RpcResult IopEmulator::handleRpc(const RpcRequest &request)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->rpc.handleRpc(request, *m_impl);
    }

    bool IopEmulator::deliverEeSifCommand(uint32_t commandId, const void *packet, size_t packetSize)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->rpc.deliverEeCommand(commandId, packet, packetSize, *m_impl);
    }

    bool IopEmulator::hasRpcServer(uint32_t sid) const noexcept
    {
        return m_impl->rpc.hasServer(sid);
    }

    void IopEmulator::onSifTransfer(const SifTransfer &transfer)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        m_impl->rpc.onSifTransfer(transfer);
    }

    uint32_t IopEmulator::allocateMemory(uint32_t size, uint32_t alignment)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->memory.allocate(size, alignment);
    }

    bool IopEmulator::freeMemory(uint32_t address)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->memory.freeAllocation(address);
    }

    bool IopEmulator::readMemory(uint32_t address, void *destination, size_t size) const
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.readRam(address, destination, size);
    }

    bool IopEmulator::writeMemory(uint32_t address, const void *source, size_t size)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return isMemoryRange(address, size) &&
               m_impl->memory.writeRam(address, source, size);
    }

    bool IopEmulator::zeroMemory(uint32_t address, size_t size)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return isMemoryRange(address, size) &&
               m_impl->memory.zeroRam(address, size);
    }

    bool IopEmulator::isMemoryRange(uint32_t address, size_t size) const
    {
        const bool physicalSegment = address < IopMemory::RamSize;
        const bool cachedSegment = address >= 0x80000000u && address < 0x80200000u;
        const bool uncachedSegment = address >= 0xA0000000u && address < 0xA0200000u;
        if (!physicalSegment && !cachedSegment && !uncachedSegment)
            return false;
        const uint32_t physical = IopMemory::physicalAddress(address);
        return physical <= IopMemory::RamSize && size <= IopMemory::RamSize - physical;
    }

    uint64_t IopEmulator::cycles() const noexcept
    {
        return m_impl->totalCycles;
    }

    uint64_t IopEmulator::instructions() const noexcept
    {
        return m_impl->totalInstructions;
    }

    uint32_t IopEmulator::loadedModuleCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->modules.size());
    }

    uint32_t IopEmulator::threadCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->kernel.threadCount());
    }

    uint32_t IopEmulator::rpcServerCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->rpc.serverCount());
    }

}
