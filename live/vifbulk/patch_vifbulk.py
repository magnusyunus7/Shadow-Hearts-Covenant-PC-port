# Writes this folder's ps2_vif1_interpreter.cpp: claude-vifunpack's, but a VIF1 UNPACK command with
# CL >= WL (every write reads a source vector: the usual STCYCL 1,1 / 4,4) is unpacked in one pass by a
# loop made for its format (V1..V4 x 32/16/8 bits, V4-5), ROW mode and whether it uses the write mask. The old loop worked out each vector's VU address with two divisions, re-read the
# vector, branched on the format, the mask and the mode, and called memcpy, for every vector; this was
# the VIF1/VU1 worker's (MTVU) top function in the field. Same results, lane by lane:
#  - V1 formats broadcast the value to all 4 lanes;
#  - V2/V3 formats keep the lanes they do not write (the old VU memory value);
#  - OFFSET (mode 1) and DIFFERENCE (mode 2) add ROW to all 4 lanes, DIFFERENCE stores the sum in ROW
#    (not for V4-5);
#  - with the mask (MASK bit and a non-zero MASK register), each lane of a write takes the data, ROW,
#    COL[min(cycle, 3)] or keeps its old value as MASK's 2 bits for that cycle and lane say;
#  - the VU address wraps at 1024 vectors; vectors are written in the same order.
# PS2X_VIF_BULK=0 = old loop. PS2X_VIF_BULK_CHECK=1 runs both (the new one on a copy of VU1 memory and
# ROW) and reports any command whose bytes differ.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-vifunpack' / 'ps2_vif1_interpreter.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:100], src.count(old))
    src = src.replace(old, new)


bulk = r'''// claude-vifbulk: whole UNPACK commands (no mask, CL >= WL) in one pass. See patch_vifbulk.py.
namespace vifbulk
{
    inline const bool g_on = []
    {
        const char *v = std::getenv("PS2X_VIF_BULK");
        const bool on = !(v && v[0] == '0');
        std::fprintf(stderr, "[vif-bulk] UNPACK commands (CL >= WL) in one pass: %s\n",
                     on ? "on (PS2X_VIF_BULK=0 = off)" : "off (PS2X_VIF_BULK=0)");
        return on;
    }();
    inline const bool g_check = []
    {
        const char *v = std::getenv("PS2X_VIF_BULK_CHECK");
        const bool on = v && v[0] == '1';
        if (on)
            std::fprintf(stderr, "[vif-bulk] check mode: both loops run, results compared\n");
        return on;
    }();

    using Fn = void (*)(uint8_t *vu, const uint8_t *src, uint32_t vuAddr, uint32_t count, uint32_t cl, uint32_t wl,
                        uint32_t *row, const uint32_t *col, uint32_t mask);

    template <int kBits, bool kZx>
    __forceinline uint32_t lane(const uint8_t *s, int c)
    {
        if constexpr (kBits == 32)
        {
            uint32_t v;
            std::memcpy(&v, s + c * 4, sizeof(v));
            return v;
        }
        else if constexpr (kBits == 16)
        {
            uint16_t r;
            std::memcpy(&r, s + c * 2, sizeof(r));
            return kZx ? static_cast<uint32_t>(r) : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(r)));
        }
        else
        {
            const uint8_t r = s[c];
            return kZx ? static_cast<uint32_t>(r) : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(r)));
        }
    }

    // kComp 1..4 lanes of kBits (32/16/8), or kBits 5 = V4-5. kAdd 0 = no ROW, 1 = OFFSET, 2 = DIFFERENCE.
    // kMask: MASK applies (mask = the MASK register, col = COL).
    template <int kComp, int kBits, int kAdd, bool kZx, bool kMask>
    void run(uint8_t *vu, const uint8_t *src, uint32_t vuAddr, uint32_t count, uint32_t cl, uint32_t wl, uint32_t *row,
             const uint32_t *col, uint32_t mask)
    {
        constexpr uint32_t kBytes = kBits == 5 ? 2u : static_cast<uint32_t>(kComp * kBits / 8);
        uint32_t r0 = row[0], r1 = row[1], r2 = row[2], r3 = row[3];
        uint32_t dest = vuAddr, cyc = 0u;
        const uint32_t skip = cl - wl;
        for (uint32_t i = 0; i < count; ++i, src += kBytes)
        {
            uint8_t *const d = vu + (dest & 0x3FFu) * 16u;
            uint32_t v[4];
            if constexpr (kBits == 5)
            {
                uint16_t p;
                std::memcpy(&p, src, sizeof(p));
                v[0] = p & 0x1Fu;
                v[1] = (p >> 5) & 0x1Fu;
                v[2] = (p >> 10) & 0x1Fu;
                v[3] = (p >> 15) & 0x01u;
            }
            else if constexpr (kComp == 1)
            {
                v[0] = v[1] = v[2] = v[3] = lane<kBits, kZx>(src, 0);
            }
            else
            {
                if constexpr (kComp < 4 && !kMask)
                    std::memcpy(v, d, sizeof(v));
                if constexpr (kComp < 4 && kMask)
                {
                    uint32_t old[4];
                    std::memcpy(old, d, sizeof(old));
                    v[2] = old[2];
                    v[3] = old[3];
                }
                v[0] = lane<kBits, kZx>(src, 0);
                v[1] = lane<kBits, kZx>(src, 1);
                if constexpr (kComp >= 3)
                    v[2] = lane<kBits, kZx>(src, 2);
                if constexpr (kComp >= 4)
                    v[3] = lane<kBits, kZx>(src, 3);
            }
            if constexpr (kMask)
            {
                // The old lane rules (pick() in the old loop), lane by lane.
                uint32_t old[4];
                std::memcpy(old, d, sizeof(old));
                const uint32_t mc = cyc > 3u ? 3u : cyc;
                const uint32_t cm = (mask >> (mc * 8u)) & 0xFFu;
                uint32_t r[4] = {r0, r1, r2, r3};
                uint32_t out[4];
                for (uint32_t f = 0; f < 4u; ++f)
                {
                    switch ((cm >> (f * 2u)) & 3u)
                    {
                    case 0u:
                    {
                        uint32_t x = v[f];
                        if constexpr (kAdd != 0)
                        {
                            x += r[f];
                            if constexpr (kAdd == 2)
                                r[f] = x;
                        }
                        out[f] = x;
                        break;
                    }
                    case 1u:
                        out[f] = r[f];
                        break;
                    case 2u:
                        out[f] = col[mc];
                        break;
                    default:
                        out[f] = old[f];
                        break;
                    }
                }
                r0 = r[0];
                r1 = r[1];
                r2 = r[2];
                r3 = r[3];
                std::memcpy(d, out, sizeof(out));
                ++dest;
                if (++cyc == wl)
                {
                    cyc = 0u;
                    dest += skip;
                }
                continue;
            }
            if constexpr (kAdd != 0)
            {
                v[0] += r0;
                v[1] += r1;
                v[2] += r2;
                v[3] += r3;
                if constexpr (kAdd == 2)
                {
                    r0 = v[0];
                    r1 = v[1];
                    r2 = v[2];
                    r3 = v[3];
                }
            }
            std::memcpy(d, v, sizeof(v));
            ++dest;
            if (++cyc == wl)
            {
                cyc = 0u;
                dest += skip;
            }
        }
        if constexpr (kAdd == 2)
        {
            row[0] = r0;
            row[1] = r1;
            row[2] = r2;
            row[3] = r3;
        }
    }

    template <int kComp, int kBits, bool kZx, bool kMask>
    Fn pickAdd(int add)
    {
        return add == 1 ? &run<kComp, kBits, 1, kZx, kMask> : add == 2 ? &run<kComp, kBits, 2, kZx, kMask> : &run<kComp, kBits, 0, kZx, kMask>;
    }

    template <int kComp, int kBits>
    Fn pickMode(int add, bool zx, bool masked)
    {
        if constexpr (kBits == 32 || kBits == 5)
        {
            (void)zx;
            return masked ? pickAdd<kComp, kBits, false, true>(add) : pickAdd<kComp, kBits, false, false>(add);
        }
        else if (zx)
            return masked ? pickAdd<kComp, kBits, true, true>(add) : pickAdd<kComp, kBits, true, false>(add);
        else
            return masked ? pickAdd<kComp, kBits, false, true>(add) : pickAdd<kComp, kBits, false, false>(add);
    }

    // The loop for this command, or nullptr for a format the old loop handles another way.
    inline Fn pick(uint32_t vn, uint32_t vl, uint32_t mode, bool zx, bool masked)
    {
        const int add = (mode == 1u || mode == 2u) ? static_cast<int>(mode) : 0;
        if (vl == 3u)
            return vn == 3u ? pickMode<4, 5>(0, false, masked) : nullptr; // V4-5 never adds ROW
        switch (vn * 4u + vl)
        {
        case 0u: return pickMode<1, 32>(add, zx, masked);
        case 1u: return pickMode<1, 16>(add, zx, masked);
        case 2u: return pickMode<1, 8>(add, zx, masked);
        case 4u: return pickMode<2, 32>(add, zx, masked);
        case 5u: return pickMode<2, 16>(add, zx, masked);
        case 6u: return pickMode<2, 8>(add, zx, masked);
        case 8u: return pickMode<3, 32>(add, zx, masked);
        case 9u: return pickMode<3, 16>(add, zx, masked);
        case 10u: return pickMode<3, 8>(add, zx, masked);
        case 12u: return pickMode<4, 32>(add, zx, masked);
        case 13u: return pickMode<4, 16>(add, zx, masked);
        case 14u: return pickMode<4, 8>(add, zx, masked);
        default: return nullptr;
        }
    }

    // Check mode bookkeeping (MTVU thread only).
    struct Check
    {
        std::vector<uint8_t> vu;
        uint32_t row[4]{};
        uint64_t commands = 0, mismatches = 0;
    };
    inline Check &check()
    {
        static thread_local Check c;
        return c;
    }
}

void PS2Memory::processVIF1Data(uint32_t srcPhys, uint32_t sizeBytes)
'''
sub('void PS2Memory::processVIF1Data(uint32_t srcPhys, uint32_t sizeBytes)\n', bulk)

sub('''            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)
            {
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                for (uint32_t writeIndex = 0; writeIndex < writeVectorCount; ++writeIndex)
                {''', '''            if (m_vu1Data && totalBytes > 0 && pos + totalBytes <= sizeBytes)
            {
                const uint8_t *srcBase = data + pos;
                uint32_t srcIndex = 0u;
                // claude-vifbulk: the whole command at once when CL >= WL.
                vifbulk::Fn bulk = nullptr;
                const bool bulkMasked = maskEnable && vif1_regs.mask != 0u;
                if (vifbulk::g_on && cl >= wl)
                    bulk = vifbulk::pick(vn, vl, vif1_regs.mode & 3u, zeroExtend, bulkMasked);
                uint32_t loopCount = writeVectorCount;
                if (bulk && !vifbulk::g_check)
                {
                    bulk(m_vu1Data, srcBase, vuAddr, writeVectorCount, cl, wl, vif1_regs.row, vif1_regs.col, vif1_regs.mask);
                    loopCount = 0u;
                }
                else if (bulk)
                {
                    vifbulk::Check &chk = vifbulk::check();
                    chk.vu.assign(m_vu1Data, m_vu1Data + PS2_VU1_DATA_SIZE);
                    std::memcpy(chk.row, vif1_regs.row, sizeof(chk.row));
                    bulk(chk.vu.data(), srcBase, vuAddr, writeVectorCount, cl, wl, chk.row, vif1_regs.col, vif1_regs.mask);
                }
                for (uint32_t writeIndex = 0; writeIndex < loopCount; ++writeIndex)
                {''')

sub('''                    std::memcpy(m_vu1Data + destOff, lanes, sizeof(lanes));
                }
            }
            pos += totalBytes;''', '''                    std::memcpy(m_vu1Data + destOff, lanes, sizeof(lanes));
                }
                if (bulk && vifbulk::g_check)
                {
                    vifbulk::Check &chk = vifbulk::check();
                    ++chk.commands;
                    const bool same = std::memcmp(chk.vu.data(), m_vu1Data, PS2_VU1_DATA_SIZE) == 0 &&
                                      std::memcmp(chk.row, vif1_regs.row, sizeof(chk.row)) == 0;
                    if (!same)
                    {
                        ++chk.mismatches;
                        if (chk.mismatches <= 20u)
                        {
                            uint32_t firstVec = 0xFFFFFFFFu;
                            for (uint32_t i = 0; i < PS2_VU1_DATA_SIZE && firstVec == 0xFFFFFFFFu; ++i)
                                if (chk.vu[i] != m_vu1Data[i])
                                    firstVec = i / 16u;
                            std::fprintf(stderr, "[vif-bulk] MISMATCH vn=%u vl=%u mode=%u mask=%08x zx=%d cl=%u wl=%u num=%u addr=%u first vec=%u row %s\\n",
                                         static_cast<unsigned>(vn), static_cast<unsigned>(vl), vif1_regs.mode & 3u,
                                         bulkMasked ? vif1_regs.mask : 0u,
                                         zeroExtend ? 1 : 0, cl, wl, writeVectorCount, vuAddr, firstVec,
                                         std::memcmp(chk.row, vif1_regs.row, sizeof(chk.row)) == 0 ? "same" : "differs");
                        }
                    }
                    if ((chk.commands & 0xFFFFu) == 0u)
                        std::fprintf(stderr, "[vif-bulk] check: %llu commands compared, %llu differ\\n",
                                     static_cast<unsigned long long>(chk.commands),
                                     static_cast<unsigned long long>(chk.mismatches));
                }
            }
            pos += totalBytes;''')

(here / 'ps2_vif1_interpreter.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'ps2_vif1_interpreter.cpp')
