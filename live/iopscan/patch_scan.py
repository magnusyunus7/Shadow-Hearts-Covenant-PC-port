# Writes src\: claude-cdseek's IOP emulator (the live one) where the sound driver's 128-channel scan
# loops skip channels whose bit is clear in one step.
#
# IOP PC histogram (claude-iophist, field bench): about a third of all IOP instructions are two
# loops of the game's sound driver (SDRV_IOP.IRX, loaded at 0x80400):
#
#   for (ch = 0; ch < 128; ++ch)              // 0x82e4c (sub 0x82e34) and 0x82f14 (sub 0x82ed0)
#       if (bit_test(mask, ch)) { ... }       // bit_test = 0x8d2a0: (mask[ch >> 5] >> (ch & 31)) & 1
#
# Few bits are ever set, so nearly every iteration is 19 instructions of nothing. When the fast path
# reaches the top of one of these loops (verified instruction by instruction, with the relocated
# mask address and call target read back from the code), it moves s0 straight to the next set bit,
# or past the end of the loop when there is none. The registers are left exactly as the skipped
# iterations leave them (s0, v0, v1, a0, a1, ra, pc), and the skipped instructions are still counted
# (19 each) in the IOP instruction and cycle totals, so emulated IOP time is unchanged. Only skips
# that fit in the fast path's current budget are taken (it already stops before any due DMA
# interrupt or guest callback). The skipped code only reads memory.
#
# PS2X_IOP_SCAN_SKIP=0 = run every iteration (old). =2 = check mode: never skips, but predicts each
# skip and compares s0 and the instruction count when the loop gets there ("[iop-scan] check").
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
shutil.rmtree(here / 'src', ignore_errors=True)
shutil.copytree(work / 'claude-cdseek' / 'src', here / 'src')
f = here / 'src' / 'emulator' / 'iop_emulator.cpp'
src = f.read_text(encoding='utf-8')
assert 'claude-iopscan' not in src


def sub(old, new):
    global src
    assert src.count(old) == 1, (old[:70], src.count(old))
    src = src.replace(old, new)


# Helper, placed right before fastBatch (inside the emulator class).
sub('''        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
        // must handle. Returns how many ran (counted in totalInstructions/totalCycles like step()).
        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {''', '''        // claude-iopscan (see patch_scan.py): sound driver channel-scan loops.
        static int scanMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_SCAN_SKIP");
                const int m = (v && v[0] == '0') ? 0 : (v && v[0] == '2') ? 2 : 1;
                std::fprintf(stderr, "[iop-scan] sound driver channel scans %s\\n",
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
        };
        uint64_t scanEpoch = 0; // serviced DMA interrupts / guest callbacks (their instructions count too)
        ScanCheck scanPending{};
        uint64_t scanChecked = 0, scanBad = 0, scanSkips = 0, scanSkipped = 0;

        // Loop shape at its top `top` (the lui): beq offset word and loop-end offset differ per loop.
        // Returns the loop's exit PC, mask address and how many iterations to skip (0 = none).
        bool scanPlan(const CpuState &cpu, const uint8_t *ram, uint32_t top, uint32_t beqWord, uint32_t endOff,
                      uint32_t bneWord, uint32_t &exitPc, uint32_t &next)
        {
            const auto word = [&](uint32_t a) { uint32_t w; std::memcpy(&w, ram + a, 4); return w; };
            if (cpu.branchPending || cpu.pendingLoad)
                return false;
            const uint32_t lui = word(top), addiu = word(top + 4u), jal = word(top + 8u);
            if ((lui & 0xFFFF0000u) != 0x3C040000u || (addiu & 0xFFFF0000u) != 0x24840000u || (jal >> 26) != 3u ||
                word(top + 12u) != 0x02002821u || word(top + 16u) != beqWord ||
                word(top + endOff) != 0x26100001u || word(top + endOff + 4u) != 0x2E030080u ||
                word(top + endOff + 8u) != bneWord || word(top + endOff + 12u) != 0u)
                return false;
            const uint32_t target = ((top + 12u) & 0xF0000000u) | ((jal & 0x03FFFFFFu) << 2);
            static constexpr uint32_t kBitTest[9] = {0x00051142u, 0x00021080u, 0x00821021u, 0x8C420000u, 0x30A4001Fu,
                                                     0x24030001u, 0x00831804u, 0x03E00008u, 0x00621024u};
            const uint32_t tphys = target & 0x1FFFFFFFu;
            if (tphys + 36u > kRamSize)
                return false;
            for (uint32_t i = 0; i < 9u; ++i)
                if (word(tphys + i * 4u) != kBitTest[i])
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

        // At the top of a scan loop: skip clear channels. Returns instructions accounted (0 = none).
        uint64_t scanSkip(CpuState &cpu, const uint8_t *ram, uint32_t phys, uint64_t budget, uint64_t now)
        {
            uint32_t beqWord, endOff, bneWord;
            if (phys == 0x82F14u) { beqWord = 0x10400016u; endOff = 0x6Cu; bneWord = 0x1460FFE2u; }
            else if (phys == 0x82E4Cu) { beqWord = 0x10400013u; endOff = 0x60u; bneWord = 0x1460FFE5u; }
            else return 0;
            const int mode = scanMode();
            if (mode == 0)
                return 0;
            uint32_t exitPc = 0, next = 0;
            if (!scanPlan(cpu, ram, phys, beqWord, endOff, bneWord, exitPc, next))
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
                    scanPending = {&cpu, newPc, next, now + cost, scanEpoch};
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
            const bool ok = cpu.gpr[16] == scanPending.s0 && now == scanPending.instructions;
            ++scanChecked;
            if (!ok && ++scanBad <= 20u)
                std::fprintf(stderr, "[iop-scan] check MISMATCH pc=%08x s0=%u want %u instr=%llu want %llu\\n", cpu.pc,
                             cpu.gpr[16], scanPending.s0, static_cast<unsigned long long>(now),
                             static_cast<unsigned long long>(scanPending.instructions));
            if ((scanChecked & 0xFFFFu) == 0u)
                std::fprintf(stderr, "[iop-scan] check %llu predictions, %llu mismatches\\n",
                             static_cast<unsigned long long>(scanChecked), static_cast<unsigned long long>(scanBad));
            scanPending = {};
        }

        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
        // must handle. Returns how many ran (counted in totalInstructions/totalCycles like step()).
        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {''')

sub('''                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                    break;''', '''                if ((phys & 0xFFFFFF00u) == 0x82E00u || (phys & 0xFFFFFF00u) == 0x82F00u)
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
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                    break;''')

# fastBatch adds n to the totals at its end; skipped instructions were added already, so keep them
# out of the final sum.
sub('''                ++n;
            }
            totalInstructions += n;
            totalCycles += n;
            return n;''', '''                ++n;
                ++plain;
            }
            totalInstructions += plain;
            totalCycles += plain;
            return n;''')
sub('''            uint8_t *const owned = memory.fastOwnedData();
            uint64_t n = 0;
            while (n < limit)''', '''            uint8_t *const owned = memory.fastOwnedData();
            uint64_t n = 0, plain = 0;
            while (n < limit)''')

sub('''            servicingDmaInterrupts = true;

            std::vector<int> completed;''', '''            servicingDmaInterrupts = true;
            ++scanEpoch;

            std::vector<int> completed;''')
sub('''            servicingGuestCallbacks = true;
            try''', '''            servicingGuestCallbacks = true;
            ++scanEpoch;
            try''')

f.write_text(src, encoding='utf-8')
print('wrote', f)
