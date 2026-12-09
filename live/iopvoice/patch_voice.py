# patch_voice.py: the sound driver's voice bit loops skip clear voices (claude-iopvoice). Patches this
# folder's src/emulator/iop_emulator.cpp (a copy of claude-iopret's, which already has iopscan's
# channel scan skip).
#
# A debug histogram of IOP instructions in a bench battle (claude-iophist2) shows one SDRV_IOP.IRX
# routine (0x81880-0x81b10) as the largest item: six loops over the 24 voices of a core, each
# testing one bit of a voice mask per pass. Most bits are clear, and a clear bit costs 7
# instructions (loops at 0x81880, 0x818f8, 0x81970, 0x819b8) or 13 (0x81a00, 0x81a94, which also
# read a byte per voice). Together about 15% of the IOP's instructions in that battle.
#
# At the top of such a loop the fast path checks the loop word by word (registers are read from the
# code; only the relocated lui/addiu immediates and the lbu offset may differ), then runs the clear
# passes itself: registers end exactly as those passes would leave them (counter, shifted bit, v1,
# and for the 13-instruction loops a1/a0/s3 from the last pass's byte), and every skipped
# instruction is counted (7 or 13 per pass) in the IOP instruction and cycle totals, so emulated
# IOP time and the timing of DMA interrupts and callbacks do not change. A skip stops before a set
# bit, at the loop exit, before a byte address outside IOP RAM, and within the fast path's budget,
# which already ends before any due event. Nothing is skipped with a branch or load delay pending.
#
# Two more loops of the same driver lead the field histogram (about 20% of its IOP instructions):
# 0x8A624 over 48 slots of 20 bytes (10 instructions per idle slot) and 0x8A9B8 over 16 channels (13
# per idle channel, only skipped while s4 is clear; with s4 set each channel tests three more masks).
# They are matched word for word at their addresses and skipped the same way.
#
# PS2X_IOP_VOICE_SKIP=0: off. =2: check mode: every skip is only predicted (all 32 registers, pc and
# instruction count) and compared when the real loop gets there ("[iop-voice] check").
import sys
from pathlib import Path

f = Path(__file__).resolve().parent / 'src' / 'emulator' / 'iop_emulator.cpp'
s = f.read_text(encoding='utf-8')
assert 'claude-iopvoice' not in s and 'claude-iopret' in s


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
    s = s.replace(old, new)


sub('''        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
''', '''        // claude-iopvoice: see patch_voice.py.
        static int voiceMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_VOICE_SKIP");
                const int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '0' ? 0 : 1));
                std::fprintf(stderr, "[iop-voice] sound driver voice loops %s (PS2X_IOP_VOICE_SKIP=%d)\\n",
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
            const int mode = voiceMode();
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
            const auto match = [&](uint32_t at, std::initializer_list<uint32_t> ws)
            {
                for (const uint32_t w : ws)
                {
                    if (word(at) != w)
                        return false;
                    at += 4u;
                }
                return true;
            };
            if (phys == 0x8A624u)
            {
                // 48 slots of 20 bytes: lhu v1,0(s1) / nop / sll v1,v1,22 / srl v1,v1,25 / beq v1,zero,T / nop ...
                // T=0x8A6C8: addiu s0,s0,1 / sltiu v1,s0,48 / bne v1,zero,top / addiu s1,s1,20
                if (!match(0x8A624u, {0x96230000u, 0u, 0x00031D80u, 0x00031E42u, 0x10600024u, 0u}) ||
                    !match(0x8A6C8u, {0x26100001u, 0x2E030030u, 0x1460FFD4u, 0x26310014u}))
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
                // 16 channels: addiu v0,zero,1 / sllv s0,v0,s5 / lhu v0,140(s6) / nop / and v0,v0,s0 / beq v0,zero,M / nop
                // M=0x8AA64: beq s4,zero,T / nop    T=0x8AB58: addiu s5,s5,1 / sltiu v0,s5,16 / bne v0,zero,top / nop
                // (with s4 set, three more masks are tested per channel: not skipped)
                if (!match(0x8A9B8u, {0x24020001u, 0x02A28004u, 0x96C2008Cu, 0u, 0x00501024u, 0x10400025u, 0u}) ||
                    !match(0x8AA64u, {0x1280003Cu, 0u}) || !match(0x8AB58u, {0x26B50001u, 0x2EA20010u, 0x1440FF95u, 0u}))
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
                // and v1,M,B / beq v1,zero,T / nop ... T: addiu C,C,1 / sltiu v1,C,24 / bne v1,zero,top / sll B,B,1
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
                // addu v1,s0,s2 / lbu a1,OFF(v1) / lui a0,HI / addiu a0,a0,LO / sll a1,a1,5 / addu a0,a0,a1 /
                // and v1,s1,s4 / beq v1,zero,+0x6c / addiu s3,a0,112 ... top+0x6c: addiu s2,s2,1 /
                // sltiu v1,s2,24 / bne v1,zero,top / sll s4,s4,1
                const uint32_t lbu = word(phys + 4u), lui = word(phys + 8u), addiu = word(phys + 12u);
                if (word(phys) != 0x02121821u || (lbu & 0xFFFF0000u) != 0x90650000u || (lui & 0xFFFF0000u) != 0x3C040000u ||
                    (addiu & 0xFFFF0000u) != 0x24840000u || word(phys + 16u) != 0x00052940u ||
                    word(phys + 20u) != 0x00852021u || word(phys + 24u) != 0x02341824u ||
                    word(phys + 28u) != 0x10600013u || word(phys + 32u) != 0x24930070u ||
                    word(phys + 0x6Cu) != 0x26520001u || word(phys + 0x70u) != 0x2E430018u ||
                    word(phys + 0x74u) != 0x1460FFE2u || word(phys + 0x78u) != 0x0014A040u)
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
                std::fprintf(stderr, "[iop-voice] %llu skips: %llu of %llu IOP instructions skipped (%.1f%%)\\n",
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
                std::fprintf(stderr, "[iop-voice] check MISMATCH pc=%08x instr=%llu want %llu\\n", cpu.pc,
                             static_cast<unsigned long long>(now), static_cast<unsigned long long>(voicePending.instructions));
                for (int r = 0; r < 32; ++r)
                    if (cpu.gpr[r] != voicePending.gpr[r])
                        std::fprintf(stderr, "[iop-voice]   r%d real=%08x predicted=%08x\\n", r, cpu.gpr[r], voicePending.gpr[r]);
            }
            if ((voiceChecked & 0xFFFFu) == 0u)
                std::fprintf(stderr, "[iop-voice] check %llu predictions, %llu mismatches, %llu dropped\\n",
                             static_cast<unsigned long long>(voiceChecked), static_cast<unsigned long long>(voiceBad),
                             static_cast<unsigned long long>(voiceDropped));
            voicePending = {};
        }

        // claude-iopfast: runs up to `limit` plain instructions; stops before anything the old step()
''')

sub('''                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    // claude-iopret''', '''                if (voicePending.cpu == &cpu) // claude-iopvoice check mode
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
                    // claude-iopret''')

if '#include <array>' not in s:
    s = '#include <array>\n' + s
s = '#include <initializer_list>\n' + s
f.write_text(s, encoding='utf-8')
print('patched', f)
