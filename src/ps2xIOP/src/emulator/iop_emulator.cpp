#include <intrin.h>
#include <atomic> // claude-hotstatic
#include <initializer_list>
#include <vector>
#include <array>
#include <algorithm>
#include "iop_run2.h" // claude-iopfast2
#include "iop_aot.h" // claude-iopaot
#include <initializer_list>
#include <array>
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
        // claude-cdseek: see servicePendingGuestCallbacks.
        constexpr uint64_t kCdvdIssuerInstructions = 256u;
        constexpr uint64_t kCdvdFallbackCycles = 1000000u;
        bool cdGateEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_IOP_CD_GATE");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        uint32_t physicalAddress(uint32_t address)
        {
            return IopMemory::physicalAddress(address);
        }

        int32_t sign16(uint32_t value)
        {
            return static_cast<int16_t>(value & 0xFFFFu);
        }

        // claude-iopret: 0 = old, 1 = on, 2 = on + check (PS2X_IOP_FAST_RET, see patch_iopret.py).
        int retMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_FAST_RET");
                const int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '0' ? 0 : 1));
                std::fprintf(stderr, "[iop-ret] returns in the fast path, inline import decode, ASCII name compare: %s (PS2X_IOP_FAST_RET=%d)\n",
                             m == 0 ? "off" : (m == 2 ? "on, checked" : "on"), m);
                return m;
            }();
            return mode;
        }
        uint64_t g_retNameChecks = 0, g_retNameBad = 0;
#define TU_NAME "iop:"
// claude-hotstatic: see patch_hot.py. hotCache<Read>() = Read(), kept after the first call.
const bool g_hotStaticsOn = []
{
    const char *v = std::getenv("PS2X_HOT_STATICS");
    const bool on = !(v && v[0] == '0');
    std::fprintf(stderr, "[hotstatic] %s switches read once and kept (PS2X_HOT_STATICS=%d)%s\n", TU_NAME,
                 on ? 1 : 0, on ? "" : ": every call reads them as before");
    return on;
}();
template <typename T, T (*Read)()>
struct HotCacheSlot
{
    static inline T value{};
    static inline std::atomic<bool> ready{false};
};
template <typename T, T (*Read)()>
inline T hotCache()
{
    using Slot = HotCacheSlot<T, Read>;
    if (Slot::ready.load(std::memory_order_acquire))
        return Slot::value;
    const T v = Read();
    if (g_hotStaticsOn)
    {
        Slot::value = v;
        Slot::ready.store(true, std::memory_order_release);
    }
    return v;
}
#undef TU_NAME
        bool idleSkipRead()
        {
            static const bool idleSkip = []
            {
                const char *v = std::getenv("PS2X_IOP_IDLE_SKIP");
                return !(v && v[0] == '0');
            }();
            return idleSkip;
        }

        bool iequalsOld(std::string_view lhs, std::string_view rhs)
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

        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            const int mode = hotCache<int, retMode>(); // claude-hotstatic
            if (mode == 0)
                return iequalsOld(lhs, rhs);
            bool same = lhs.size() == rhs.size();
            for (size_t i = 0; same && i < lhs.size(); ++i)
            {
                const unsigned char a = static_cast<unsigned char>(lhs[i]), b = static_cast<unsigned char>(rhs[i]);
                same = (a >= 'A' && a <= 'Z' ? a + 32u : a) == (b >= 'A' && b <= 'Z' ? b + 32u : b);
            }
            if (mode == 2)
            {
                ++g_retNameChecks;
                if (same != iequalsOld(lhs, rhs) && ++g_retNameBad <= 20u)
                    std::fprintf(stderr, "[iop-ret] NAME MISMATCH %.*s vs %.*s\n", static_cast<int>(lhs.size()), lhs.data(),
                                 static_cast<int>(rhs.size()), rhs.data());
            }
            return same;
        }

        // claude-libid: see patch_libid.py.
        enum class IopLib : uint8_t { None, sysmem, cdvdman, loadcore, sifman, thbase, threadman, thsemap, thevent, sifcmd, intrman, secrman, modload, ioman, vblank, timrman, dmacman, stdio, sysclib, heaplib };
        IopLib classifyLib(std::string_view lib)
        {
            if (lib.size() > 15u)
                return IopLib::None;
            char low[16];
            for (size_t i = 0; i < lib.size(); ++i)
            {
                const unsigned char c = static_cast<unsigned char>(lib[i]);
                low[i] = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32u : c);
            }
            switch (lib.size())
            {
            case 5:
                if (std::memcmp(low, "ioman", 5) == 0) return IopLib::ioman;
                if (std::memcmp(low, "stdio", 5) == 0) return IopLib::stdio;
                break;
            case 6:
                if (std::memcmp(low, "sysmem", 6) == 0) return IopLib::sysmem;
                if (std::memcmp(low, "sifman", 6) == 0) return IopLib::sifman;
                if (std::memcmp(low, "thbase", 6) == 0) return IopLib::thbase;
                if (std::memcmp(low, "sifcmd", 6) == 0) return IopLib::sifcmd;
                if (std::memcmp(low, "vblank", 6) == 0) return IopLib::vblank;
                break;
            case 7:
                if (std::memcmp(low, "cdvdman", 7) == 0) return IopLib::cdvdman;
                if (std::memcmp(low, "thsemap", 7) == 0) return IopLib::thsemap;
                if (std::memcmp(low, "thevent", 7) == 0) return IopLib::thevent;
                if (std::memcmp(low, "intrman", 7) == 0) return IopLib::intrman;
                if (std::memcmp(low, "secrman", 7) == 0) return IopLib::secrman;
                if (std::memcmp(low, "modload", 7) == 0) return IopLib::modload;
                if (std::memcmp(low, "timrman", 7) == 0) return IopLib::timrman;
                if (std::memcmp(low, "dmacman", 7) == 0) return IopLib::dmacman;
                if (std::memcmp(low, "sysclib", 7) == 0) return IopLib::sysclib;
                if (std::memcmp(low, "heaplib", 7) == 0) return IopLib::heaplib;
                break;
            case 8:
                if (std::memcmp(low, "loadcore", 8) == 0) return IopLib::loadcore;
                break;
            case 9:
                if (std::memcmp(low, "threadman", 9) == 0) return IopLib::threadman;
                break;
            default:
                break;
            }
            return IopLib::None;
        }
        int libIdModeRead()
        {
            const char *v = std::getenv("PS2X_IOP_LIB_ID");
            const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
            std::fprintf(stderr, "[iop-libid] import handlers found by library id: %s (PS2X_IOP_LIB_ID=%d)\n",
                         m == 0 ? "off, name compares" : (m == 2 ? "on, checked against the name compares" : "on"), m);
            return m;
        }
        const int libIdMode = libIdModeRead();
        uint64_t g_libIdChecks = 0, g_libIdBad = 0;
        __declspec(noinline) bool libIsSlow(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 0)
                return iequals(name, wantName);
            const bool same = lib == want;
            if (libIdMode == 2)
            {
                ++g_libIdChecks;
                if (same != iequals(name, wantName) && ++g_libIdBad <= 20u)
                    std::fprintf(stderr, "[iop-libid] check MISMATCH %.*s vs %.*s\n", static_cast<int>(name.size()), name.data(),
                                 static_cast<int>(wantName.size()), wantName.data());
                if ((g_libIdChecks & ((1ull << 22) - 1u)) == 0u)
                    std::fprintf(stderr, "[iop-libid] check %llu tests, %llu mismatches\n",
                                 static_cast<unsigned long long>(g_libIdChecks), static_cast<unsigned long long>(g_libIdBad));
            }
            return same;
        }
        // claude-spu2ref: the default mode's test inline; modes 0 and 2 run the body above.
        __forceinline bool libIs(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 1)
                return lib == want;
            return libIsSlow(lib, name, want, wantName);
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
        inline const int g_ret = ps2x::iop::detail::retMode(); // claude-iopret
        inline uint64_t g_retFast = 0, g_retStep = 0, g_retBad = 0, g_decChecks = 0, g_decBad = 0;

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
            // claude-cdseek: cdvdman completion held until thread issuerThread has run up to
            // issuerMark instructions (or totalCycles reaches fallbackAt). issuerThread 0 = no hold.
            int issuerThread = 0;
            uint64_t issuerMark = 0;
            uint64_t fallbackAt = 0;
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
            // claude-libid: the library classified once (see patch_libid.py).
            const IopLib lib = libIdMode != 0 ? classifyLib(call.library) : IopLib::None;
            const uint32_t a0 = cpu.gpr[4];
            auto setV0 = [&](uint32_t value)
            {
                cpu.gpr[2] = value;
            };

            if (libIs(lib, call.library, IopLib::sysmem, "sysmem") && sysmem.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (libIs(lib, call.library, IopLib::cdvdman, "cdvdman") && cdvd.dispatchImport(call.ordinal, cpu))
            {
                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    ScheduledGuestCallback done{
                        callback->address,
                        callback->gp,
                        callback->reason,
                    };
                    if (cdGateEnabled() && sliceThreadId != 0 && &cpu == sliceCpu && callDepth == 0u)
                    {
                        done.issuerThread = sliceThreadId;
                        done.issuerMark = threadInstructions(sliceThreadId) + kCdvdIssuerInstructions;
                        done.fallbackAt = totalCycles + kCdvdFallbackCycles;
                    }
                    pendingGuestCallbacks.emplace(totalCycles + kCdvdCompletionCycles, done);
                }
                return ImportDisposition::Handled;
            }

            if (libIs(lib, call.library, IopLib::loadcore, "loadcore") && loadcore.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (libIs(lib, call.library, IopLib::sifman, "sifman") && call.ordinal == 32u)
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
            if ((libIs(lib, call.library, IopLib::thbase, "thbase") || libIs(lib, call.library, IopLib::threadman, "threadman")) &&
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
            if (libIs(lib, call.library, IopLib::thbase, "thbase") || libIs(lib, call.library, IopLib::threadman, "threadman"))
            {
                return kernel.dispatchThreadImport(call.ordinal, cpu, totalCycles)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::thsemap, "thsemap"))
            {
                return kernel.dispatchSemaphoreImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::thevent, "thevent"))
            {
                return kernel.dispatchEventImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::sifcmd, "sifcmd"))
            {
                return rpc.dispatchSifCmdImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::intrman, "intrman") && intrman.dispatchImport(call.ordinal, cpu, *this))
                return ImportDisposition::Handled;
            if (libIs(lib, call.library, IopLib::secrman, "secrman"))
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
            if (libIs(lib, call.library, IopLib::modload, "modload") && call.ordinal == 13u)
            {
                checkKelfPathCallback = {a0, cpu.gpr[28]};
                setV0(0);
                return ImportDisposition::Handled;
            }
            if (libIs(lib, call.library, IopLib::ioman, "ioman") && ioman.dispatchImport(call.ordinal, cpu, *this))
                return ImportDisposition::Handled;
            if (libIs(lib, call.library, IopLib::sifman, "sifman"))
            {
                return rpc.dispatchSifManImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::vblank, "vblank") && vblank.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
#ifdef PS2X_DMA_WORST
            if ((call.ordinal == 23u || call.ordinal == 24u) && std::strcmp(call.library.c_str(), "timrman") == 0)
                aimMusicStart(cpu.gpr[31]);
#endif
            if (libIs(lib, call.library, IopLib::timrman, "timrman") && timrman.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (libIs(lib, call.library, IopLib::dmacman, "dmacman"))
            {
                setV0(0);
                return ImportDisposition::Handled;
            }
            if (libIs(lib, call.library, IopLib::stdio, "stdio") && stdio.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (libIs(lib, call.library, IopLib::sysclib, "sysclib"))
            {
                return sysclib.dispatchImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (libIs(lib, call.library, IopLib::heaplib, "heaplib") && heaplib.dispatchImport(call.ordinal, cpu))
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

        // claude-iopret: IopImportRegistry::decode() on the raw RAM words (same search, same result).
        std::optional<IopImportCall> decodeImport(uint32_t pc)
        {
            const uint32_t physicalPc = pc & 0x1FFFFFFFu;
            if (iopfast::g_ret == 0 || (physicalPc & 3u) != 0u || physicalPc + 8u > kRamSize)
                return imports.decode(pc);
            const uint8_t *const ram = memory.fastRamData();
            const auto word = [ram](uint32_t a)
            {
                uint32_t w;
                std::memcpy(&w, ram + a, 4);
                return w;
            };
            std::optional<IopImportCall> out;
            const uint32_t delay = word(physicalPc + 4u);
            if (word(physicalPc) == 0x03E00008u && (delay & 0xFFFF0000u) == 0x24000000u)
            {
                const uint32_t searchBegin = physicalPc > 0x10000u ? physicalPc - 0x10000u : 0u;
                for (uint32_t candidate = physicalPc; candidate >= searchBegin + 20u; candidate -= 4u)
                {
                    const uint32_t table = candidate - 20u;
                    if (word(table) != 0x41E00000u)
                    {
                        if (candidate == searchBegin + 20u)
                            break;
                        continue;
                    }
                    const uint32_t stubs = table + 20u;
                    if (physicalPc < stubs || ((physicalPc - stubs) & 7u) != 0u)
                        continue;
                    bool valid = false;
                    for (uint32_t stub = stubs; stub + 7u < kRamSize && stub <= physicalPc; stub += 8u)
                    {
                        if (word(stub) == 0u && word(stub + 4u) == 0u)
                            break;
                        if (stub == physicalPc)
                        {
                            valid = true;
                            break;
                        }
                    }
                    if (valid)
                    {
                        size_t length = 0u;
                        while (length < 8u && ram[table + 12u + length] != 0u)
                            ++length;
                        uint16_t version;
                        std::memcpy(&version, ram + table + 8u, 2);
                        out = IopImportCall{std::string(reinterpret_cast<const char *>(ram + table + 12u), length),
                                            static_cast<uint16_t>(delay & 0xFFFFu), version};
                        break;
                    }
                }
            }
            if (iopfast::g_ret == 2)
            {
                const auto ref = imports.decode(pc);
                ++iopfast::g_decChecks;
                const bool same = ref.has_value() == out.has_value() &&
                                  (!ref || (ref->library == out->library && ref->ordinal == out->ordinal &&
                                            ref->version == out->version));
                if (!same && ++iopfast::g_decBad <= 20u)
                    std::fprintf(stderr, "[iop-ret] DECODE MISMATCH pc=%08x\n", pc);
                if ((iopfast::g_decChecks & ((1ull << 20) - 1u)) == 0u)
                    std::fprintf(stderr, "[iop-ret] check: %llu import decodes, %llu mismatches; %llu name compares, %llu mismatches\n",
                                 static_cast<unsigned long long>(iopfast::g_decChecks),
                                 static_cast<unsigned long long>(iopfast::g_decBad),
                                 static_cast<unsigned long long>(g_retNameChecks),
                                 static_cast<unsigned long long>(g_retNameBad));
            }
            return out;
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
            if (const auto import = maybeImport ? decodeImport(cpu.pc) : std::nullopt)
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

        // claude-iopscan (see patch_scan.py): sound driver channel-scan loops.
        static int scanMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_SCAN_SKIP");
                const int m = (v && v[0] == '0') ? 0 : (v && v[0] == '2') ? 2 : 1;
                std::fprintf(stderr, "[iop-scan] sound driver channel scans %s\n",
                             m == 0 ? "run every channel (PS2X_IOP_SCAN_SKIP=0)"
                                    : m == 2 ? "checked against the full loop (PS2X_IOP_SCAN_SKIP=2)"
                                             : "skip channels whose bit is clear");
                return m;
            }();
            return mode;
        }
        struct ScanCheck
        {
            const CpuState *cpu = nullptr;
            uint32_t pc = 0, s0 = 0;
            uint64_t instructions = 0;
            uint64_t epoch = 0;
            std::array<uint32_t, 32> gpr{}; // claude-scan3
            uint32_t hi = 0, lo = 0;
            uint32_t loop = 0;
        };
        uint64_t scanCheckedLoop[3] = {}; // claude-scan3
        uint64_t scanEpoch = 0; // serviced DMA interrupts / guest callbacks (their instructions count too)
        ScanCheck scanPending{};
        uint64_t scanChecked = 0, scanBad = 0, scanSkips = 0, scanSkipped = 0;

        // FNV-1a over n words of the driver's code: loops are recognised by it, so that no code of the game is in this file.
        static uint32_t codeHash(const uint8_t *ram, uint32_t at, uint32_t n, uint32_t h = 2166136261u)
        {
            for (; n != 0u; --n, at += 4u)
            {
                uint32_t w;
                std::memcpy(&w, ram + at, 4);
                h = (h ^ w) * 16777619u;
            }
            return h;
        }

        // Loop shape at its top `top`: `code` is the hash of its fixed words, the loop-end offset differs per loop.
        // Returns the loop's exit PC, mask address and how many iterations to skip (0 = none).
        bool scanPlan(const CpuState &cpu, const uint8_t *ram, uint32_t top, uint32_t endOff, uint32_t code,
                      uint32_t &exitPc, uint32_t &next)
        {
            const auto word = [&](uint32_t a) { uint32_t w; std::memcpy(&w, ram + a, 4); return w; };
            if (cpu.branchPending || cpu.pendingLoad)
                return false;
            const uint32_t lui = word(top), addiu = word(top + 4u), jal = word(top + 8u);
            if ((lui & 0xFFFF0000u) != 0x3C040000u || (addiu & 0xFFFF0000u) != 0x24840000u || (jal >> 26) != 3u ||
                codeHash(ram, top + endOff, 4u, codeHash(ram, top + 12u, 2u)) != code)
                return false;
            const uint32_t target = ((top + 12u) & 0xF0000000u) | ((jal & 0x03FFFFFFu) << 2);
            const uint32_t tphys = target & 0x1FFFFFFFu;
            if (tphys + 36u > kRamSize)
                return false;
            if (codeHash(ram, tphys, 9u) != 0xCB6ED04Au) // the driver's bit test
                return false;
            const uint32_t mask = ((lui & 0xFFFFu) << 16) + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(addiu & 0xFFFFu)));
            const uint32_t mphys = mask & 0x1FFFFFFFu;
            if ((mphys & 3u) != 0u || mphys + 16u > kRamSize)
                return false;
            const uint32_t s0 = cpu.gpr[16];
            if (s0 >= 128u)
                return false;
            next = s0;
            while (next < 128u && ((word(mphys + (next >> 5) * 4u) >> (next & 31u)) & 1u) == 0u)
                ++next;
            exitPc = top + endOff + 16u;
            return true;
        }

        // claude-scan3 (patch_scan3.py)
        static bool scan3Read()
        {
            const char *v = std::getenv("PS2X_IOP_SCAN3");
            const bool on = !(v && v[0] == '0');
            std::fprintf(stderr, "[iop-scan3] third sound driver channel scan %s (PS2X_IOP_SCAN3=%d)\n", on ? "skips clear channels" : "runs every channel", on ? 1 : 0);
            return on;
        }
        const bool scan3On = scan3Read();
        struct IopProf
        {
            bool on = [] { const char *v = std::getenv("PS2X_IOP_PROF"); return !(v && v[0] == '0'); }();
            uint32_t calls = 0, samples = 0, random = 1;
            uint32_t bucket[8192] = {}; // 256-byte pieces of IOP RAM
        };
        IopProf iopProf{};
        // One random instruction of the sound work (see fastBatchNew).
        __declspec(noinline) void iopProfAdd(uint32_t pc)
        {
            ++iopProf.bucket[(pc & 0x1FFFFFu) >> 8];
            if (++iopProf.samples < 2048u)
                return;
            char line[320];
            int at = 0;
            for (int k = 0; k < 10; ++k)
            {
                size_t best = 0;
                for (size_t i = 1; i < 8192u; ++i)
                    if (iopProf.bucket[i] > iopProf.bucket[best])
                        best = i;
                at += std::snprintf(line + at, sizeof(line) - static_cast<size_t>(at), " %05x=%.0f%%", static_cast<unsigned>(best << 8),
                                    100.0 * iopProf.bucket[best] / iopProf.samples);
                iopProf.bucket[best] = 0;
            }
            std::fprintf(stderr, "[iop-prof] %.0fM instructions so far; where:%s\n", static_cast<double>(totalInstructions) / 1e6, line);
            std::memset(iopProf.bucket, 0, sizeof(iopProf.bucket));
            iopProf.samples = 0;
        }

        // At the top of a scan loop: skip clear channels. Returns instructions accounted (0 = none).
        uint64_t scanSkip(CpuState &cpu, const uint8_t *ram, uint32_t phys, uint64_t budget, uint64_t now)
        {
            uint32_t endOff, code;
            if (phys == 0x82F14u) { endOff = 0x6Cu; code = 0xADE8B7CDu; }
            else if (phys == 0x82E4Cu) { endOff = 0x60u; code = 0x80CB1CD1u; }
            else if (phys == 0x8CB08u && scan3On) { endOff = 0x38u; code = 0x5B3D8829u; } // claude-scan3
            else return 0;
            const int mode = hotCache<int, scanMode>(); // claude-hotstatic
            if (mode == 0)
                return 0;
            uint32_t exitPc = 0, next = 0;
            if (!scanPlan(cpu, ram, phys, endOff, code, exitPc, next))
                return 0;
            const uint32_t s0 = cpu.gpr[16];
            const uint32_t k = next - s0;
            if (k == 0u)
                return 0;
            constexpr uint64_t kPerIteration = 19u;
            const uint64_t cost = kPerIteration * k;
            const uint32_t pcHigh = cpu.pc & 0xE0000000u;
            const uint32_t newPc = next < 128u ? cpu.pc : (pcHigh | exitPc);
            if (mode == 2)
            {
                if (scanPending.cpu == nullptr)
                {
                    scanPending = {&cpu, newPc, next, now + cost, scanEpoch};
                    scanPending.gpr = cpu.gpr; // claude-scan3: as the skip below leaves them
                    scanPending.gpr[16] = next;
                    scanPending.gpr[2] = 0u;
                    scanPending.gpr[3] = next < 128u ? 1u : 0u;
                    scanPending.gpr[4] = (next - 1u) & 31u;
                    scanPending.gpr[5] = next - 1u;
                    scanPending.gpr[31] = cpu.pc + 16u;
                    scanPending.hi = cpu.hi;
                    scanPending.lo = cpu.lo;
                    scanPending.loop = phys == 0x8CB08u ? 2u : phys == 0x82F14u ? 1u : 0u;
                }
                return 0;
            }
            if (cost > budget)
                return 0;
            const uint32_t last = next - 1u; // the last skipped channel
            cpu.gpr[16] = next;               // s0
            cpu.gpr[2] = 0u;                  // v0: bit_test result
            cpu.gpr[3] = next < 128u ? 1u : 0u; // v1: sltiu s0 < 128
            cpu.gpr[4] = last & 31u;          // a0
            cpu.gpr[5] = last;                // a1
            cpu.gpr[31] = cpu.pc + 16u;       // ra: return address of the jal
            cpu.pc = newPc;
            ++scanSkips;
            scanSkipped += k;
            return cost;
        }

        // Check mode: compare a prediction when its loop reaches the predicted PC.
        void scanCheckAt(const CpuState &cpu, uint64_t now)
        {
            if (scanPending.cpu != &cpu || cpu.pc != scanPending.pc)
                return;
            // At the predicted PC the loop must have the predicted s0 after exactly the predicted count.
            if (cpu.gpr[16] != scanPending.s0 && scanPending.s0 < 128u)
                return; // an earlier pass through the loop top (s0 smaller): keep waiting
            if (scanPending.epoch != scanEpoch)
            {
                scanPending = {}; // a handler ran in between: its instructions are in the count
                return;
            }
            const bool ok = cpu.gpr == scanPending.gpr && cpu.hi == scanPending.hi && cpu.lo == scanPending.lo &&
                            !cpu.branchPending && !cpu.pendingLoad && now == scanPending.instructions; // claude-scan3: all registers
            ++scanCheckedLoop[scanPending.loop];
            ++scanChecked;
            if (!ok && ++scanBad <= 20u)
                std::fprintf(stderr, "[iop-scan] check MISMATCH pc=%08x s0=%u want %u instr=%llu want %llu\n", cpu.pc,
                             cpu.gpr[16], scanPending.s0, static_cast<unsigned long long>(now),
                             static_cast<unsigned long long>(scanPending.instructions));
            if ((scanChecked & 0xFFFFu) == 0u)
                std::fprintf(stderr, "[iop-scan] check %llu predictions, %llu mismatches (loops %llu/%llu/%llu)\n",
                             static_cast<unsigned long long>(scanChecked), static_cast<unsigned long long>(scanBad),
                             static_cast<unsigned long long>(scanCheckedLoop[0]), static_cast<unsigned long long>(scanCheckedLoop[1]),
                             static_cast<unsigned long long>(scanCheckedLoop[2]));
            scanPending = {};
        }

        // claude-iopvoice: see patch_voice.py.
        static int voiceMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_VOICE_SKIP");
                const int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '0' ? 0 : 1));
                std::fprintf(stderr, "[iop-voice] sound driver voice loops %s (PS2X_IOP_VOICE_SKIP=%d)\n",
                             m == 0 ? "run every pass" : (m == 2 ? "predict skips and check them" : "skip clear voices"), m);
                return m;
            }();
            return mode;
        }
        struct VoiceCheck
        {
            const CpuState *cpu = nullptr;
            uint32_t pc = 0, counterReg = 0, counter = 0;
            std::array<uint32_t, 32> gpr{};
            uint64_t instructions = 0, epoch = 0;
        };
        VoiceCheck voicePending{};
        uint64_t voiceChecked = 0, voiceBad = 0, voiceDropped = 0, voiceSkips = 0, voiceSkipped = 0;

        // At the top of one of the six voice loops: run its clear passes. Returns instructions
        // accounted (0 = nothing skipped; the loop then runs normally).
        uint64_t voiceSkip(CpuState &cpu, const uint8_t *ram, uint32_t phys, uint64_t budget, uint64_t now)
        {
            const bool wide = phys == 0x81A00u || phys == 0x81A94u;
            const bool field = phys == 0x8A624u || phys == 0x8A9B8u;
            if (!wide && !field && phys != 0x81880u && phys != 0x818F8u && phys != 0x81970u && phys != 0x819B8u)
                return 0;
            const int mode = hotCache<int, voiceMode>(); // claude-hotstatic
            if (mode == 0 || cpu.branchPending || cpu.pendingLoad)
                return 0;
            if (mode == 2 && voicePending.cpu != nullptr)
                return 0;
            const auto word = [&](uint32_t a) { uint32_t w; std::memcpy(&w, ram + a, 4); return w; };
            const auto target = [](uint32_t at, uint32_t w)
            { return at + 4u + (static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(w & 0xFFFFu))) << 2); };
            std::array<uint32_t, 32> g = cpu.gpr;
            uint32_t k = 0, perPass = 0, counterReg = 0, exitPc = 0;
            bool exited = false;
            if (phys == 0x8A624u)
            {
                // 48 slots of 20 bytes, each skipped while bits 3 to 9 of its first halfword are clear (s0 = index, s1 = slot, v1 = test).
                if (codeHash(ram, 0x8A624u, 6u) != 0xB9773D83u ||
                    codeHash(ram, 0x8A6C8u, 4u) != 0x154B5B9Cu)
                    return 0;
                perPass = 10u;
                counterReg = 16u;
                exitPc = 0x8A6D8u;
                while (static_cast<uint64_t>(k + 1u) * perPass <= budget)
                {
                    const uint32_t a = g[17], ph = a & 0x1FFFFFFFu;
                    if ((a & 1u) != 0u || ph + 1u >= kRamSize)
                        break; // the real lhu goes to step()
                    uint16_t h;
                    std::memcpy(&h, ram + ph, 2);
                    if ((h & 0x3F8u) != 0u) // (h << 22) >> 25
                        break;
                    g[16] += 1u;
                    g[3] = g[16] < 48u ? 1u : 0u;
                    g[17] += 20u;
                    ++k;
                    if (g[3] == 0u)
                    {
                        exited = true;
                        break;
                    }
                }
            }
            else if (phys == 0x8A9B8u)
            {
                // 16 channels (s5), each skipped while its bit is clear in the halfword at s6 + 140; v0 = test, s0 = the bit.
                // (with s4 set, three more masks are tested per channel: not skipped)
                if (codeHash(ram, 0x8A9B8u, 7u) != 0x0871B21Du ||
                    codeHash(ram, 0x8AA64u, 2u) != 0x60777521u || codeHash(ram, 0x8AB58u, 4u) != 0x9D99EB69u)
                    return 0;
                if (g[20] != 0u)
                    return 0;
                const uint32_t a = g[22] + 140u, ph = a & 0x1FFFFFFFu;
                if ((a & 1u) != 0u || ph + 1u >= kRamSize)
                    return 0;
                uint16_t h;
                std::memcpy(&h, ram + ph, 2); // nothing in the clear passes stores
                perPass = 13u;
                counterReg = 21u;
                exitPc = 0x8AB68u;
                while ((h & (1u << (g[21] & 31u))) == 0u && static_cast<uint64_t>(k + 1u) * perPass <= budget)
                {
                    g[16] = 1u << (g[21] & 31u); // s0
                    g[21] += 1u;                 // s5
                    g[2] = g[21] < 16u ? 1u : 0u; // v0
                    ++k;
                    if (g[2] == 0u)
                    {
                        exited = true;
                        break;
                    }
                }
            }
            else if (!wide)
            {
                // Any loop of the form: 24 channels (counter C), each skipped while bit B of mask M is clear, B moving up by one.
                const uint32_t w0 = word(phys), w1 = word(phys + 4u);
                if ((w0 & 0xFC00FFFFu) != 0x00001824u || (w1 & 0xFFFF0000u) != 0x10600000u || word(phys + 8u) != 0u)
                    return 0;
                const uint32_t m = (w0 >> 21) & 31u, b = (w0 >> 16) & 31u;
                const uint32_t t = target(phys + 4u, w1);
                if (t + 16u > kRamSize || t <= phys + 8u)
                    return 0;
                const uint32_t w2 = word(t), c = (w2 >> 21) & 31u;
                if ((w2 & 0xFC00FFFFu) != 0x24000001u || ((w2 >> 16) & 31u) != c ||
                    word(t + 4u) != (0x2C030018u | (c << 21)) || (word(t + 8u) & 0xFFFF0000u) != 0x14600000u ||
                    target(t + 8u, word(t + 8u)) != phys || word(t + 12u) != (0x00000040u | (b << 16) | (b << 11)))
                    return 0;
                if (m == 0u || b == 0u || c == 0u || m == 3u || b == 3u || c == 3u || m == b || m == c || b == c)
                    return 0;
                perPass = 7u;
                counterReg = c;
                exitPc = t + 16u;
                while ((g[m] & g[b]) == 0u && static_cast<uint64_t>(k + 1u) * perPass <= budget)
                {
                    g[3] = 0u; // and v1
                    g[c] += 1u;
                    g[3] = g[c] < 24u ? 1u : 0u;
                    g[b] <<= 1;
                    ++k;
                    if (g[3] == 0u)
                    {
                        exited = true;
                        break;
                    }
                }
            }
            else
            {
                // 24 channels (s2): address of the channel's data in s3, skipped while its bit (s4) is clear in the mask s1.
                const uint32_t lbu = word(phys + 4u), lui = word(phys + 8u), addiu = word(phys + 12u);
                if ((lbu & 0xFFFF0000u) != 0x90650000u || (lui & 0xFFFF0000u) != 0x3C040000u ||
                    (addiu & 0xFFFF0000u) != 0x24840000u ||
                    codeHash(ram, phys + 0x6Cu, 4u, codeHash(ram, phys + 16u, 5u, codeHash(ram, phys, 1u))) != 0xC57DB429u)
                    return 0;
                const uint32_t off = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(lbu & 0xFFFFu)));
                const uint32_t a0base = ((lui & 0xFFFFu) << 16) +
                                        static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(addiu & 0xFFFFu)));
                perPass = 13u;
                counterReg = 18u;
                exitPc = phys + 0x7Cu;
                while ((g[17] & g[20]) == 0u && static_cast<uint64_t>(k + 1u) * perPass <= budget)
                {
                    const uint32_t v1 = g[16] + g[18];
                    const uint32_t byte = (v1 + off) & 0x1FFFFFFFu;
                    if (byte >= kRamSize)
                        break; // the real lbu goes to step()
                    g[5] = ram[byte];               // a1 (lbu, then sll a1,a1,5)
                    g[4] = a0base + (g[5] << 5);    // a0
                    g[5] <<= 5;
                    g[19] = g[4] + 112u;            // s3 (delay slot of the beq)
                    g[18] += 1u;                    // s2
                    g[3] = g[18] < 24u ? 1u : 0u;   // v1
                    g[20] <<= 1;                    // s4
                    ++k;
                    if (g[3] == 0u)
                    {
                        exited = true;
                        break;
                    }
                }
            }
            if (k == 0u)
                return 0;
            const uint64_t cost = static_cast<uint64_t>(k) * perPass;
            const uint32_t newPc = exited ? ((cpu.pc & 0xE0000000u) | exitPc) : cpu.pc;
            if (mode == 2)
            {
                voicePending = {&cpu, newPc, counterReg, g[counterReg], g, now + cost, scanEpoch};
                return 0;
            }
            cpu.gpr = g;
            cpu.pc = newPc;
            cpu.exception = false; // as exec() leaves them after any instruction
            cpu.yielded = false;
            ++voiceSkips;
            voiceSkipped += cost;
            if ((voiceSkips & ((1ull << 16) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-voice] %llu skips: %llu of %llu IOP instructions skipped (%.1f%%)\n",
                             static_cast<unsigned long long>(voiceSkips), static_cast<unsigned long long>(voiceSkipped),
                             static_cast<unsigned long long>(now + cost), 100.0 * static_cast<double>(voiceSkipped) / static_cast<double>(now + cost));
            return cost;
        }

        // Check mode: compare a prediction when its loop reaches the predicted pc and counter.
        void voiceCheckAt(const CpuState &cpu, uint64_t now)
        {
            if (voicePending.cpu != &cpu)
                return;
            if (now > voicePending.instructions || voicePending.epoch != scanEpoch)
            {
                ++voiceDropped; // passed without matching, or a handler ran in between (its instructions count too)
                voicePending = {};
                return;
            }
            if (cpu.pc != voicePending.pc || cpu.gpr[voicePending.counterReg] != voicePending.counter)
                return;
            const bool ok = cpu.gpr == voicePending.gpr && now == voicePending.instructions;
            ++voiceChecked;
            if (!ok && ++voiceBad <= 20u)
            {
                std::fprintf(stderr, "[iop-voice] check MISMATCH pc=%08x instr=%llu want %llu\n", cpu.pc,
                             static_cast<unsigned long long>(now), static_cast<unsigned long long>(voicePending.instructions));
                for (int r = 0; r < 32; ++r)
                    if (cpu.gpr[r] != voicePending.gpr[r])
                        std::fprintf(stderr, "[iop-voice]   r%d real=%08x predicted=%08x\n", r, cpu.gpr[r], voicePending.gpr[r]);
            }
            if ((voiceChecked & 0xFFFFu) == 0u)
                std::fprintf(stderr, "[iop-voice] check %llu predictions, %llu mismatches, %llu dropped\n",
                             static_cast<unsigned long long>(voiceChecked), static_cast<unsigned long long>(voiceBad),
                             static_cast<unsigned long long>(voiceDropped));
            voicePending = {};
        }

        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
        // must handle. Returns how many ran (counted in totalInstructions/totalCycles like step()).
        // claude-iopfast2: see patch_fast2.py.
        static int fast2Mode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_FAST2");
                int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '3' ? 3 : (v[0] == '0' ? 0 : 1)));
                const bool otherCheck = iopfast::g_check || iopfast::g_ret == 2 || scanMode() == 2 || voiceMode() == 2;
                if (otherCheck && m != 0)
                    m = 0;
                std::fprintf(stderr, "[iop-fast2] IOP fast path batches %s (PS2X_IOP_FAST2=%d%s)\n",
                             m == 0 ? "in the old loop" : (m == 2 ? "in both loops, compared" : (m == 3 ? "alternating old and new loop, timed" : "with the CPU state in locals")), m,
                             otherCheck ? ", old loop while another IOP check mode is on" : "");
                return m;
            }();
            return mode;
        }
        iopfast2::HookBits fast2Hooks{};
        bool fast2HooksReady = false;
        // claude-iopcalls: the instruction that ended a fast batch runs at once (patch_iostep.py).
        static int ioStepRead()
        {
            const char *v = std::getenv("PS2X_IOP_IOSTEP");
            const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-iostep] instruction ending a fast batch %s (PS2X_IOP_IOSTEP=%d)\n",
                         mode == 0 ? "goes round the loop first (as before)" : mode == 2 ? "steps at once, with check" : "steps at once", mode);
            return mode;
        }
        const int ioStepMode = ioStepRead();
        bool ioStepStopped = false;
        uint64_t ioSteps = 0u, ioStepBad = 0u;
        void ioStepCheck(CpuState &cpu, uint8_t *ram, uint8_t *owned)
        {
            bool bad = memory.hasDmaEvent();
            if (!servicingDmaInterrupts)
                for (const auto &entry : pendingDmaInterrupts)
                    bad = bad || entry.second <= totalCycles;
            if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                bad = bad || pendingGuestCallbacks.begin()->first <= totalCycles;
            // The fast loop again at this pc must stop after 0 instructions (undo anything it did).
            CpuState copy = cpu;
            iopfast2::UndoEntry undo[4];
            size_t undoCount = 0u;
            uint32_t stop = 0u;
            const uint64_t k = iopfast2::runPlain<true>(copy, ram, owned, 1u, iopfast::g_ret == 1, fast2Hooks, stop, undo, &undoCount);
            for (size_t i = undoCount; i-- > 0u;)
            {
                std::memcpy(ram + undo[i].phys, undo[i].ram, 4);
                std::memcpy(owned + undo[i].phys, undo[i].owned, 4);
            }
            bad = bad || k != 0u || stop != iopfast2::StopStep;
            if (bad && ++ioStepBad <= 20u)
                std::fprintf(stderr, "[iop-iostep] CHECK FAILED pc=%08x k=%llu stop=%u\n", cpu.pc, static_cast<unsigned long long>(k), stop);
            if ((ioSteps & ((1ull << 22) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-iostep] check: %llu instructions stepped at once, %llu failed checks\n",
                             static_cast<unsigned long long>(ioSteps), static_cast<unsigned long long>(ioStepBad));
        }
        std::vector<iopfast2::UndoEntry> fast2Undo;
        uint64_t fast2Batches = 0, fast2Instructions = 0, fast2Bad = 0;

        // The old loop without its hooks: stops where runPlain stops.
        uint64_t fast2Old(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast, uint32_t &stop)
        {
            uint64_t n = 0;
            stop = iopfast2::StopLimit;
            while (n < limit)
            {
                const uint32_t pc = cpu.pc;
                if (pc == kThreadReturnSentinel || pc == kCallReturnSentinel)
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                const uint32_t phys = pc & 0x1FFFFFFFu;
                if (phys >= kRamSize || (phys & 3u) != 0u)
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                if (fast2Hooks.test(phys))
                {
                    stop = iopfast2::StopHook;
                    break;
                }
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u)
                    {
                        stop = iopfast2::StopStep;
                        break;
                    }
                }
                if (!iopfast::exec(cpu, instruction, ram, owned))
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                ++n;
            }
            return n;
        }

        // Check mode: runPlain with an undo log, rewind, the old loop, compare; keeps the old result.
        uint64_t fast2Check(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast, uint32_t &stop)
        {
            limit = std::min<uint64_t>(limit, 4096u);
            if (fast2Undo.size() < 4096u)
                fast2Undo.resize(4096u);
            const CpuState before = cpu;
            size_t undoCount = 0;
            uint32_t stopNew = 0;
            const uint64_t kNew = aotMode != 0 && retFast
                                      ? iopaot::run<true>(cpu, ram, owned, limit, fast2Hooks, stopNew, fast2Undo.data(), &undoCount) // claude-iopaot
                                      : iopfast2::runPlain<true>(cpu, ram, owned, limit, retFast, fast2Hooks, stopNew,
                                                           fast2Undo.data(), &undoCount);
            const CpuState fast = cpu;
            std::vector<std::array<uint8_t, 8>> after(undoCount);
            for (size_t i = 0; i < undoCount; ++i)
            {
                std::memcpy(after[i].data(), ram + fast2Undo[i].phys, 4);
                std::memcpy(after[i].data() + 4, owned + fast2Undo[i].phys, 4);
            }
            for (size_t i = undoCount; i-- > 0;)
            {
                std::memcpy(ram + fast2Undo[i].phys, fast2Undo[i].ram, 4);
                std::memcpy(owned + fast2Undo[i].phys, fast2Undo[i].owned, 4);
            }
            cpu = before;
            const uint64_t kOld = fast2Old(cpu, ram, owned, limit, retFast, stop);
            bool same = kOld == kNew && stop == stopNew && iopfast::sameState(cpu, fast);
            for (size_t i = 0; same && i < undoCount; ++i)
                same = std::memcmp(after[i].data(), ram + fast2Undo[i].phys, 4) == 0 &&
                       std::memcmp(after[i].data() + 4, owned + fast2Undo[i].phys, 4) == 0;
            ++fast2Batches;
            fast2Instructions += kOld;
            if (!same && ++fast2Bad <= 20u)
            {
                std::fprintf(stderr, "[iop-fast2] check MISMATCH start pc=%08x: old %llu instr stop %u pc %08x, new %llu instr stop %u pc %08x\n",
                             before.pc, static_cast<unsigned long long>(kOld), stop, cpu.pc,
                             static_cast<unsigned long long>(kNew), stopNew, fast.pc);
                for (int r = 0; r < 32; ++r)
                    if (cpu.gpr[r] != fast.gpr[r])
                        std::fprintf(stderr, "[iop-fast2]   r%d old=%08x new=%08x\n", r, cpu.gpr[r], fast.gpr[r]);
            }
            if ((fast2Batches & ((1ull << 18) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-fast2] check (%.1f%% in translated code) %llu batches, %llu instructions, %llu mismatches\n",
                             100.0 * static_cast<double>(iopaot::g_inCode) / static_cast<double>(iopaot::g_inCode + iopaot::g_inInterpreter + 1u), // claude-iopaot
                             static_cast<unsigned long long>(fast2Batches), static_cast<unsigned long long>(fast2Instructions),
                             static_cast<unsigned long long>(fast2Bad));
            return kOld;
        }

        // Timing mode (3): old and new loop alternate every 65536 batches; CPU cycles per instruction each.
        uint64_t fast2TimeBatches = 0, fast2Cycles[2] = {}, fast2Count[2] = {};
        const int fast2ModeCached = fast2Mode(); // read once: a function-local static costs a TLS check per call
        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {
            const int mode2 = fast2ModeCached;
            if (mode2 == 0)
                return fastBatchOld(cpu, limit);
            if (mode2 == 3)
            {
                const int old = static_cast<int>((fast2TimeBatches++ >> 16) & 1u);
                const uint64_t t0 = __rdtsc();
                const uint64_t n = old ? fastBatchOld(cpu, limit) : fastBatchNew(cpu, limit, 1);
                fast2Cycles[old] += __rdtsc() - t0;
                fast2Count[old] += n;
                if ((fast2TimeBatches & ((1ull << 21) - 1u)) == 0u && fast2Count[0] != 0u && fast2Count[1] != 0u)
                {
                    const double c0 = static_cast<double>(fast2Cycles[0]) / static_cast<double>(fast2Count[0]);
                    const double c1 = static_cast<double>(fast2Cycles[1]) / static_cast<double>(fast2Count[1]);
                    std::fprintf(stderr, "[iop-fast2] time: new %.1f, old %.1f TSC ticks per IOP instruction (%.2fx; %llu / %llu instructions)\n",
                                 c0, c1, c1 / c0,
                                 static_cast<unsigned long long>(fast2Count[0]), static_cast<unsigned long long>(fast2Count[1]));
                }
                return n;
            }
            return fastBatchNew(cpu, limit, mode2);
        }

        // claude-iopaot (patch_iopaot.py)
        static int aotRead()
        {
            const char *v = std::getenv("PS2X_IOP_AOT");
            const int m = v && (v[0] == '0' || v[0] == '3') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-aot] sound driver code %s (%u pieces; PS2X_IOP_AOT=%d)\n",
                         m == 0 ? "interpreted" : m == 3 ? "translated and interpreted in turn, timed" : "translated ahead of time", iopaot::kEntryCount, m);
            return m;
        }
        const int aotMode = aotRead();
        uint64_t aotCalls = 0, aotCycles[2] = {}, aotCount[2] = {};
        __declspec(noinline) uint64_t aotTimed(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, uint32_t &stop)
        {
            const int old = static_cast<int>((aotCalls++ >> 16) & 1u);
            const uint64_t t0 = __rdtsc();
            const uint64_t n = old ? iopfast2::runPlain<false>(cpu, ram, owned, limit, true, fast2Hooks, stop)
                                   : iopaot::run<false>(cpu, ram, owned, limit, fast2Hooks, stop);
            aotCycles[old] += __rdtsc() - t0;
            aotCount[old] += n;
            if ((aotCalls & ((1ull << 21) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-aot] time: translated %.1f, interpreted %.1f TSC ticks per instruction (%llu / %llu); translated runs: %.1f%% of instructions in translated code\n",
                             static_cast<double>(aotCycles[0]) / static_cast<double>(aotCount[0]), static_cast<double>(aotCycles[1]) / static_cast<double>(aotCount[1]),
                             static_cast<unsigned long long>(aotCount[0]), static_cast<unsigned long long>(aotCount[1]),
                             100.0 * static_cast<double>(iopaot::g_inCode) / static_cast<double>(iopaot::g_inCode + iopaot::g_inInterpreter));
            return n;
        }

        uint64_t fastBatchNew(CpuState &cpu, uint64_t limit, int mode2)
        {
            uint8_t *const ram = memory.fastRamData();
            uint8_t *const owned = memory.fastOwnedData();
            if (!fast2HooksReady)
            {
                // Every pc where scanSkip or voiceSkip can act (both return 0 anywhere else).
                for (const uint32_t h : {0x82E4Cu, 0x82F14u, 0x81880u, 0x818F8u, 0x81970u, 0x819B8u, 0x81A00u, 0x81A94u,
                                         0x8A624u, 0x8A9B8u})
                    fast2Hooks.set(h);
                if (scan3On) // claude-scan3
                    fast2Hooks.set(0x8CB08u);
                iopaot::init(fast2Hooks); // claude-iopaot
                fast2HooksReady = true;
            }
            const uint32_t status = cpu.cop0[12];
            if ((status & 3u) == 1u && memory.interruptControl() != 0u &&
                (memory.interruptStatus() & memory.interruptMask()) != 0u)
                return 0;
            const bool retFast = iopfast::g_ret == 1;
            uint64_t n = 0, plain = 0;
            bool atStep = false; // claude-iopcalls
            while (n < limit)
            {
                uint32_t stop = 0;
                uint64_t cap = limit - n;
                bool sample = false;
                if (iopProf.on && (++iopProf.calls & 7u) == 0u) // claude-scan3
                {
                    iopProf.random = iopProf.random * 1664525u + 1013904223u;
                    const uint64_t r = (iopProf.random >> 20) + 1u;
                    sample = r < cap;
                    cap = sample ? r : cap;
                }
                const uint64_t k = mode2 == 2 ? fast2Check(cpu, ram, owned, cap, retFast, stop)
                               : aotMode == 1 && retFast ? iopaot::run<false>(cpu, ram, owned, cap, fast2Hooks, stop) // claude-iopaot
                               : aotMode == 3 && retFast ? aotTimed(cpu, ram, owned, cap, stop)
                                              : iopfast2::runPlain<false>(cpu, ram, owned, cap, retFast, fast2Hooks, stop);
                n += k;
                plain += k;
                if (sample && stop == iopfast2::StopLimit && k == cap)
                    iopProfAdd(cpu.pc);
                if (stop == iopfast2::StopStep)
                {
                    atStep = true; // claude-iopcalls
                    break;
                }
                if (stop != iopfast2::StopHook || n >= limit)
                    continue; // StopLimit in check mode (4096 cap) or the budget is used up: the loop test decides
                // At a hook pc, exactly as the old loop: the skips first, else this one instruction.
                const uint32_t phys = cpu.pc & 0x1FFFFFFFu;
                const uint64_t skipped = (phys == 0x82E4Cu || phys == 0x82F14u || phys == 0x8CB08u)
                                             ? scanSkip(cpu, ram, phys, limit - n, totalInstructions + plain)
                                             : voiceSkip(cpu, ram, phys, limit - n, totalInstructions + plain);
                if (skipped != 0u)
                {
                    totalInstructions += skipped;
                    totalCycles += skipped;
                    n += skipped;
                    continue;
                }
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u)
                        break;
                }
                if (!iopfast::exec(cpu, instruction, ram, owned))
                    break;
                ++n;
                ++plain;
            }
            totalInstructions += plain;
            totalCycles += plain;
            if (atStep && ioStepMode != 0 && mode2 == 1 && n < limit) // claude-iopcalls
            {
                // What runCpu did next: its servicing pass (nothing due) and, after n == 0 from the
                // next fastBatch at this pc, step().
                if (n != 0u && !servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    ++scanEpoch;
                ++ioSteps;
                if (ioStepMode == 2)
                    ioStepCheck(cpu, ram, owned);
                if (!step(cpu))
                    ioStepStopped = true;
                return n + 1u;
            }
            return n;
        }

        uint64_t fastBatchOld(CpuState &cpu, uint64_t limit)
        {
            uint8_t *const ram = memory.fastRamData();
            uint8_t *const owned = memory.fastOwnedData();
            uint64_t n = 0, plain = 0;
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
                if ((phys & 0xFFFFFF00u) == 0x82E00u || (phys & 0xFFFFFF00u) == 0x82F00u || (phys & 0xFFFFFF00u) == 0x8CB00u)
                {
                    if (scanPending.cpu == &cpu)
                        scanCheckAt(cpu, totalInstructions + plain);
                    if (const uint64_t skipped = scanSkip(cpu, ram, phys, limit - n, totalInstructions + plain))
                    {
                        totalInstructions += skipped;
                        totalCycles += skipped;
                        n += skipped;
                        continue;
                    }
                }
                if (voicePending.cpu == &cpu) // claude-iopvoice check mode
                    voiceCheckAt(cpu, totalInstructions + plain);
                if ((phys & 0xFFFFFC00u) == 0x81800u || phys == 0x8A624u || phys == 0x8A9B8u) // claude-iopvoice
                {
                    if (const uint64_t skipped = voiceSkip(cpu, ram, phys, limit - n, totalInstructions + plain))
                    {
                        totalInstructions += skipped;
                        totalCycles += skipped;
                        n += skipped;
                        continue;
                    }
                }
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    // claude-iopret: a jr ra whose delay slot is not `addiu zero, zero, n` is never an
                    // import stub (IopImportRegistry::decode returns nothing), so step() would just run it.
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (iopfast::g_ret == 0 || (delay & 0xFFFF0000u) == 0x24000000u)
                    {
                        ++iopfast::g_retStep;
                        break;
                    }
                    if (iopfast::g_ret == 2)
                    {
                        ++iopfast::g_retFast;
                        if (imports.decode(pc).has_value() && ++iopfast::g_retBad <= 20u)
                            std::fprintf(stderr, "[iop-ret] MISMATCH pc=%08x is an import stub\n", pc);
                        if ((iopfast::g_retFast & ((1ull << 22) - 1u)) == 0u)
                            std::fprintf(stderr, "[iop-ret] check: %llu returns in the fast path, %llu left to step(), %llu mismatches\n",
                                         static_cast<unsigned long long>(iopfast::g_retFast),
                                         static_cast<unsigned long long>(iopfast::g_retStep),
                                         static_cast<unsigned long long>(iopfast::g_retBad));
                    }
                }
                if (iopfast::g_check ? !fastExecChecked(cpu, instruction, ram, owned)
                                     : !iopfast::exec(cpu, instruction, ram, owned))
                    break;
                ++n;
                ++plain;
            }
            totalInstructions += plain;
            totalCycles += plain;
            return n;
        }

        static_assert(kRamSize == 2u * 1024u * 1024u, "iop_run2.h assumes 2 MB of IOP RAM"); // claude-iopfast2

        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)
        {
            CpuState *previous = activeCpu;
            activeCpu = &cpu;
            const uint64_t start = totalInstructions;
            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
#ifdef PS2X_IRQ_WORST
                bool worstHere = false;
                if (callDepth == 0u && memory.interruptControl() == 0u && soundCode(cpu.pc) && timerDue())
                {
                    if (worstLeft == 0u)
                        worstLeft = 1u + worstRandom() % 60u;
                    else if (--worstLeft == 0u)
                    {
                        worstHit = true;
                        if (++worstCount <= 3u || (worstCount & (worstCount - 1u)) == 0u)
                            std::fprintf(stderr, "[iop-worst] %llu sound timer ticks aimed at protected sound code, pc=%05x\n", static_cast<unsigned long long>(worstCount), cpu.pc);
                        break;
                    }
                    worstHere = true;
                }
                else
                    worstLeft = 0u;
#else
                constexpr bool worstHere = false;
#endif
                bool ranFast = false;
                if (iopfast::g_on && !memory.hasDmaEvent() && !worstHere)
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
                    if (ioStepStopped) // claude-iopcalls: step() inside the batch stopped the CPU
                    {
                        ioStepStopped = false;
                        break;
                    }
                }
                if (!ranFast && !step(cpu))
                    break;
                if (!interruptsOff()) // claude-irqgate
                {
                    gateSince = ~0ull;
                    gateOver = false;
                }
                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty() && !aimHolds(cpu.pc) &&
                    !(interruptsOff() && dmaDue() && gateHolds(0, cpu.pc, static_cast<uint32_t>(pendingDmaInterrupts.begin()->first))))
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles) &&
                    !(interruptsOff() && callbackDue() && gateHolds(1, cpu.pc, pendingGuestCallbacks.begin()->second.function)))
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
        // claude-irqgate: true = something is due but the running thread has interrupts off, so it waits.
        // Only called with something due. kind: 0 DMA end, 1 callback, 2 timer, 3 other thread.
        // Also true inside a handler (timer, completion callback, command from the EE): on a PS2 handlers do not interrupt each
        // other. PS2X_IOP_IRQ_GATE=2 = only the stretches with interrupts off.
        static int gateMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_IRQ_GATE");
                return v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            }();
            return mode;
        }
        bool interruptsOff() const { return memory.interruptControl() == 0u || (handlerDepth != 0u && gateMode() == 1); }
        struct HandlerScope
        {
            uint32_t &depth;
            explicit HandlerScope(uint32_t &d) : depth(d) { ++depth; }
            ~HandlerScope() { --depth; }
        };
        uint32_t handlerDepth = 0u;
        bool gateHolds(int kind, uint32_t pc, uint32_t what)
        {
            if (!interruptsOff() || (gateIgnore && handlerDepth == 0u))
            {
                gateSince = ~0ull;
                return false;
            }
            static const bool on = []
            {
                const bool r = gateMode() != 0;
                std::fprintf(stderr, "[iop-gate] interrupts-off stretches on the IOP: %s (PS2X_IOP_IRQ_GATE)\n", gateMode() == 1 ? "kept whole, and handlers" : r ? "kept whole" : "cut into (old)");
                return r;
            }();
            if (gateSince == ~0ull)
            {
                gateSince = totalCycles;
                gateSeen = 0;
            }
            if ((gateSeen & (1u << kind)) == 0u) // each kind once per stretch; kind 3 = a slice ended inside one
            {
                gateSeen |= 1u << kind;
                ++gateHits[kind];
                const uint64_t all = gateHits[kind];
                if ((kind < 3 && (all <= 12u || (all & (all - 1u)) == 0u)) || totalCycles - gateReport > 1100000000ull) // ~30 s
                {
                    gateReport = totalCycles;
                    std::fprintf(stderr, "[iop-gate] due with interrupts off: kind %d pc=%05x what=%05x; so far dma %llu callback %llu timer %llu thread %llu, let in after the limit %llu\n",
                                 kind, pc, what, static_cast<unsigned long long>(gateHits[0]), static_cast<unsigned long long>(gateHits[1]),
                                 static_cast<unsigned long long>(gateHits[2]), static_cast<unsigned long long>(gateHits[3]), static_cast<unsigned long long>(gateLate));
                }
            }
            if (!on)
                return false;
            if (totalCycles - gateSince < kGateCycles)
                return true;
            if (!gateOver)
            {
                gateOver = true;
                ++gateLate;
                if (gateLate <= 20u)
                    std::fprintf(stderr, "[iop-gate] interrupts off for too long at pc=%05x, letting kind %d in\n", pc, kind);
            }
            return false;
        }
        bool dmaDue() const
        {
            for (const auto &entry : pendingDmaInterrupts)
                if (entry.second <= totalCycles)
                    return true;
            return false;
        }
#ifdef PS2X_IRQ_WORST
        // Test build: a due timer waits (up to ~1 ms) for the sound driver's next interrupts-off stretch, and the slice ends at a
        // random instruction in it. Old behaviour: the timer handler runs right there. With the gate: right after the stretch.
        bool timerDue() { return timrman.nextEventCycle(~0ull) <= totalCycles; }
        static bool soundCode(uint32_t pc) { pc &= 0x1FFFFFFFu; return pc >= 0x80400u && pc < 0x90000u; }
        uint32_t worstRandom() { worstSeed = worstSeed * 1664525u + 1013904223u; return worstSeed >> 8; }
        // true = the timer is kept waiting for a better moment
        bool worstTimerWaits()
        {
            if (!timerDue())
            {
                worstSince = ~0ull;
                return false;
            }
            if (worstSince == ~0ull)
                worstSince = totalCycles;
            if (worstHit)
            {
                worstHit = false;
                worstSince = ~0ull;
                return false;
            }
            if (totalCycles - worstSince < 37000u)
                return true;
            worstSince = ~0ull;
            return false;
        }
        uint64_t worstSince = ~0ull, worstCount = 0;
        uint32_t worstSeed = 1, worstLeft = 0;
        bool worstHit = false;
#endif
#ifdef PS2X_DMA_WORST
        // Test build: a finished sound upload (irq 0x28) waits up to ~100 ms for the 8 instructions in which the sound driver
        // writes back the flag byte 0x902c8 when it starts a piece of music, and is let in there.
        bool aimHolds(uint32_t pc)
        {
            const auto it = pendingDmaInterrupts.find(0x28);
            if (it == pendingDmaInterrupts.end() || it->second > totalCycles)
            {
                aimSince = ~0ull;
                if (totalCycles > aimKeep)
                    aimDone = false;
                return false;
            }
            if (aimDone || !aimLast())
                return false;
            if (aimSince == ~0ull)
                aimSince = totalCycles;
            pc &= 0x1FFFFFFFu;
            if ((pc >= 0x8beacu && pc <= 0x8bec4u) || (pc >= 0x8e124u && pc <= 0x8e13cu) || (pc >= 0x8e048u && pc <= 0x8e05cu))
            {
                aimDone = true;
                ++aimCount;
                std::fprintf(stderr, "[iop-aim] %llu upload interrupts aimed at the flag write, pc=%05x\n", static_cast<unsigned long long>(aimCount), pc);
                return false;
            }
            if (totalCycles - aimSince > 11000000u)
                aimDone = true;
            return !aimDone;
        }
        // only one upload in the driver's ring: nothing starts after it
        bool aimLast() const { return ((read8(0x90302u) - read8(0x90303u)) & 7u) == 1u; }
        // Called when the driver starts its music timer (StartHardTimer, returning to ra): the flag write follows at once.
        void aimMusicStart(uint32_t ra)
        {
            ra &= 0x1FFFFFFFu;
            if (ra != 0x8bea4u && ra != 0x8e11cu && ra != 0x8e040u)
                return;
            const auto it = pendingDmaInterrupts.find(0x28);
            const bool running = it != pendingDmaInterrupts.end() && aimLast();
            ++aimStarts;
            aimHits += running;
            std::fprintf(stderr, "[iop-aim] music start %llu ra=%05x flag=%02x upload %s; hit so far %llu\n", static_cast<unsigned long long>(aimStarts), ra, read8(0x902c8u),
                         running ? "RUNNING, finished here" : "not running", static_cast<unsigned long long>(aimHits));
            if (running)
            {
                it->second = totalCycles + 6u;
                aimDone = true;
                aimSince = totalCycles;
                aimKeep = totalCycles + 40u;
            }
        }
        uint64_t aimStarts = 0, aimHits = 0, aimKeep = 0;
        uint64_t aimSince = ~0ull, aimCount = 0;
        bool aimDone = false;
#else
        static constexpr bool aimHolds(uint32_t) { return false; }
#endif
        bool callbackDue() const { return !pendingGuestCallbacks.empty() && pendingGuestCallbacks.begin()->first <= totalCycles; }

        void servicePendingDmaInterrupts()
        {
            if (servicingDmaInterrupts || pendingDmaInterrupts.empty())
                return;

            servicingDmaInterrupts = true;
            ++scanEpoch;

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
                    const HandlerScope handler(handlerDepth);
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
            std::vector<ScheduledGuestCallback> held;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                const ScheduledGuestCallback &c = it->second;
                // claude-cdseek: the thread that issued the CD command has not got on yet. Put the
                // callback back a little later (keeps the fast paths' next-event times valid).
                if (c.issuerThread != 0 && totalCycles < c.fallbackAt &&
                    threadInstructions(c.issuerThread) < c.issuerMark)
                    held.push_back(c);
                else
                    callbacks.push_back(c);
                it = pendingGuestCallbacks.erase(it);
            }
            for (const ScheduledGuestCallback &c : held)
            {
                if (++cdHeldCount <= 5)
                    std::fprintf(stderr, "[iop-cd] completion callback fn=0x%x held: issuing thread %d has not run on yet (%llu held so far)\n",
                                 c.function, c.issuerThread, static_cast<unsigned long long>(cdHeldCount));
                pendingGuestCallbacks.emplace(totalCycles + 64u, c);
            }
            if (callbacks.empty())
                return;

            servicingGuestCallbacks = true;
            ++scanEpoch;
            try
            {
                for (const ScheduledGuestCallback &callback : callbacks)
                {
                    if (callback.function != 0u)
                    {
                        const HandlerScope handler(handlerDepth);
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
                const bool idleSkip = hotCache<bool, idleSkipRead>(); // claude-hotstatic
                if (idleSkip && idleEpoch == stateEpoch && totalCycles < idleUntil && target <= idleUntil)
                {
                    totalCycles = target;
                    return;
                }
                while (totalCycles < target)
                {
                    idleEpoch = ~0ull;
                    IopThread *next = nullptr;
                    if (gateOwner != 0) // claude-irqgate: the last slice ended with interrupts off
                    {
                        if (gateHolds(timrman.nextEventCycle(~0ull) <= totalCycles ? 2 : 3, gateOwnerPc, static_cast<uint32_t>(gateOwner)))
                            next = kernel.beginSame(gateOwner);
                        gateOwner = 0;
                    }
                    if (!next)
                    {
                    if (!aimHolds(0u))
                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
#ifdef PS2X_IRQ_WORST
                    if (!worstTimerWaits())
#endif
                    {
                    const HandlerScope handler(handlerDepth);
                    timrman.serviceDue(totalCycles, *this);
                    }
                    next = kernel.beginNextReady(totalCycles);
#ifdef PS2X_IRQ_WORST
                    if (!next && timerDue())
                    {
                        worstSince = ~0ull;
                        timrman.serviceDue(totalCycles, *this);
                        next = kernel.beginNextReady(totalCycles);
                    }
#endif
                    }
                    if (!next)
                    {
                        // Earliest timed event, unbounded (the original seeded
                        // this with target; min(target, ...) below is the same).
                        uint64_t nextWake = kernel.nextWakeCycle(~0ull);
                        for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
#ifdef PS2X_DMA_WORST
                            nextWake = std::min(nextWake, std::max(completionCycle, totalCycles + 2000u));
#else
                            nextWake = std::min(nextWake, completionCycle);
#endif
                        if (!pendingGuestCallbacks.empty())
                            nextWake = std::min(nextWake, pendingGuestCallbacks.begin()->first);
                        nextWake = timrman.nextEventCycle(nextWake);
                        idleUntil = nextWake;
                        idleEpoch = stateEpoch;
                        totalCycles = std::max(totalCycles + 1u, std::min(target, nextWake));
                        continue;
                    }
                    const uint64_t before = totalCycles;
                    // claude-cdseek: per-thread instruction counts (threadInstructions()).
                    sliceThreadId = next->id;
                    sliceCpu = &next->cpu;
                    sliceStartInstructions = totalInstructions;
                    // claude-irqgate: interrupts are off, but by another thread that has blocked since.
                    gateIgnore = memory.interruptControl() == 0u && gateThread != next->id;
                    runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                    threadInstructionCounts[next->id] += totalInstructions - sliceStartInstructions;
                    sliceThreadId = 0;
                    sliceCpu = nullptr;
                    const bool gateYielded = next->cpu.yielded || next->cpu.stopped; // claude-irqgate
                    const int gateId = next->id;
                    const uint32_t gatePc = next->cpu.pc;
                    if (memory.interruptControl() != 0u)
                        gateThread = 0;
                    else if (!gateIgnore)
                    {
                        gateThread = gateId;
                        if (!gateYielded)
                        {
                            gateOwner = gateId;
                            gateOwnerPc = gatePc;
                        }
                    }
                    gateIgnore = false;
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
        // claude-cdseek
        int sliceThreadId = 0;
        // claude-irqgate
        static constexpr uint64_t kGateCycles = 200000u;
        bool gateIgnore = false, gateOver = false;
        int gateThread = 0, gateOwner = 0;
        uint32_t gateOwnerPc = 0, gateSeen = 0;
        uint64_t gateSince = ~0ull, gateLate = 0, gateReport = 0;
        uint64_t gateHits[4] = {};
        const CpuState *sliceCpu = nullptr;
        uint64_t sliceStartInstructions = 0;
        std::map<int, uint64_t> threadInstructionCounts;
        uint64_t cdHeldCount = 0;
        uint64_t threadInstructions(int id) const
        {
            const auto it = threadInstructionCounts.find(id);
            uint64_t n = it == threadInstructionCounts.end() ? 0u : it->second;
            if (id == sliceThreadId)
                n += totalInstructions - sliceStartInstructions;
            return n;
        }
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

    // claude-hotstatic: the old switch reads, unchanged (hotCache keeps their first value).
    bool spu2LiteRead()
    {
        static const bool spu2Lite = []
        {
            const char *v = std::getenv("PS2X_SPU2_LOCK_SKIP");
            return !(v && v[0] == '0');
        }();
        return spu2Lite;
    }
    uint64_t iopSyncQuantumRead()
    {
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
        return quantum;
    }

    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)
    {
        ++m_impl->stateEpoch; // invalidates the runCycles idle window
        return m_impl->stopModule(moduleId, result);
    }

    // claude-fiopoll: see patch_fiopoll.py.
    namespace
    {
        uint32_t fioPollRead()
        {
            const char *e = std::getenv("PS2X_IOP_FIO_POLL_US");
            uint32_t us = e && *e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 10)) : 1000u;
            if (us != 0u)
                us = std::clamp<uint32_t>(us, 100u, 30000u);
            std::fprintf(stderr, "[fio-poll] file module command poll: %s (PS2X_IOP_FIO_POLL_US=%u)\n",
                         us == 0u || us == 100u ? "the game's 100 us" : "slower", us);
            return us;
        }
        const uint32_t g_fioPollUs = fioPollRead();
        uint32_t g_fioPollTick = 0u;
        bool g_fioPollApplied = false;
        void fioPollCheck(uint8_t *ram)
        {
            // Look every 1024 calls until applied, then every 65536 (a reloaded module is patched again).
            const uint32_t mask = g_fioPollApplied ? 0xFFFFu : 0x3FFu;
            if ((++g_fioPollTick & mask) != 0u)
                return;
            const uint32_t want = 0x24030000u | g_fioPollUs;
            uint32_t h = 2166136261u; // hash of the four words around the wait, as the module comes from the disc
            for (uint32_t k = 0; k < 4u; ++k)
            {
                uint32_t w;
                std::memcpy(&w, ram + 0x4618Cu + 4u * k, 4);
                h = (h ^ w) * 16777619u;
            }
            if (h == 0x63C81E5Fu)
            {
                std::memcpy(ram + 0x46190u, &want, 4);
                if (!g_fioPollApplied)
                    std::fprintf(stderr, "[fio-poll] file module found, command poll 100 -> %u us\n", g_fioPollUs);
                g_fioPollApplied = true;
            }
        }
    }

    // claude-gamefast (patch_iopquiet.py)
    namespace
    {
        int g_iopQuiet = -1;
        __declspec(noinline) void iopQuietSetup()
        {
            const char *v = std::getenv("PS2X_IOP_QUIET");
            g_iopQuiet = !(v && v[0] == '0') && g_hotStaticsOn && hotCache<bool, spu2LiteRead>() && hotCache<uint64_t, iopSyncQuantumRead>() <= 1u &&
                                 hotCache<bool, idleSkipRead>()
                             ? 1
                             : 0;
            std::fprintf(stderr, "[iop-quiet] short path while the IOP waits: %s (PS2X_IOP_QUIET)\n", g_iopQuiet ? "on" : "off");
        }
    }
    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        Impl &m = *m_impl;
        const uint64_t total = m.eeCycleCarry + eeCycles, target = m.totalCycles + total / 8u;
        const bool poll = g_fioPollUs != 0u && g_fioPollUs != 100u;
        const uint32_t tick = g_fioPollTick + 1u;
        if (g_iopQuiet > 0 && m.idleEpoch == m.stateEpoch && m.totalCycles < m.idleUntil && target <= m.idleUntil &&
            (!poll || (tick & (g_fioPollApplied ? 0xFFFFu : 0x3FFu)) != 0u) && spu2().advanceQuiet(eeCycles))
        {
            if (poll)
                g_fioPollTick = tick;
            m.eeCycleCarry = total % 8u;
            m.totalCycles = target;
            return;
        }
        runEeCyclesLong(eeCycles);
    }

    void IopEmulator::runEeCyclesLong(uint64_t eeCycles) noexcept
    {
        if (g_iopQuiet < 0)
            iopQuietSetup();
        if (g_fioPollUs != 0u && g_fioPollUs != 100u) // claude-fiopoll
            fioPollCheck(m_impl->memory.fastRamData());
        // claude-gtlite: PS2X_SPU2_LOCK_SKIP=0 = always take the SPU2 mutex (old).
        const bool spu2Lite = hotCache<bool, spu2LiteRead>(); // claude-hotstatic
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
        const uint64_t quantum = hotCache<uint64_t, iopSyncQuantumRead>(); // claude-hotstatic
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
        const Impl::HandlerScope handler(m_impl->handlerDepth);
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
