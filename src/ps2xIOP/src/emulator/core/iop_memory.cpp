#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <array>
#include "iop_memory.h"
#include "iop_spu2.h"

#include <algorithm>
#include <cstring>

namespace
{
    // Diagnostic (PS2X_SPU2DIAG=1): what the game's sound driver does with the SPU2.
    // Every ~3 s: write counts per SPU2 register offset. Also key-on writes and SPU2 DMA starts.
    struct Spu2Diag
    {
        bool enabled = std::getenv("PS2X_SPU2DIAG") != nullptr;
        std::array<uint32_t, 0x800 / 2> counts{};
        uint64_t total = 0u;
        uint32_t summaries = 0u;
        uint32_t konLogs = 0u;
        std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    };
    Spu2Diag &spu2Diag()
    {
        static Spu2Diag d;
        return d;
    }

    void spu2DiagWrite(uint32_t phys, uint32_t value)
    {
        Spu2Diag &d = spu2Diag();
        if (!d.enabled)
            return;
        const uint32_t off = (phys - 0x1F900000u) & 0x7FEu;
        ++d.counts[off / 2u];
        ++d.total;
        // KON0/KON1 (0x1A0/0x1A2) for core 0, +0x400 for core 1.
        const uint32_t local = off & 0x3FFu;
        if ((local == 0x1A0u || local == 0x1A2u) && value != 0u && d.konLogs < 200u && off < 0x760u)
        {
            ++d.konLogs;
            std::fprintf(stderr, "[spu2:kon] core=%u %s mask=%04x\n", off >= 0x400u ? 1u : 0u,
                         local == 0x1A0u ? "voices0-15" : "voices16-23", value & 0xFFFFu);
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - d.last > std::chrono::seconds(3) && d.summaries < 40u)
        {
            d.last = now;
            ++d.summaries;
            std::fprintf(stderr, "[spu2:summary] %llu writes so far; busiest offsets:", static_cast<unsigned long long>(d.total));
            std::array<uint32_t, 0x800 / 2> idx{};
            for (uint32_t i = 0; i < idx.size(); ++i)
                idx[i] = i;
            std::partial_sort(idx.begin(), idx.begin() + 24, idx.end(), [&](uint32_t a, uint32_t b)
                              { return d.counts[a] > d.counts[b]; });
            for (uint32_t k = 0; k < 24u && d.counts[idx[k]] != 0u; ++k)
                std::fprintf(stderr, " %03x:%u", idx[k] * 2u, d.counts[idx[k]]);
            std::fprintf(stderr, "\n");
        }
    }
}

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint32_t kDmaSpu0Chcr = 0x1F8010C8u;
        constexpr uint32_t kDmaSpu1Chcr = 0x1F801508u;
        constexpr uint32_t kDmaStart = 1u << 24u;
        constexpr int kDmaSpu0Irq = 0x24;
        constexpr int kDmaSpu1Irq = 0x28;

        uint32_t alignUp(uint32_t value, uint32_t alignment)
        {
            return (value + alignment - 1u) & ~(alignment - 1u);
        }
    }

    IopMemory::IopMemory()
        : m_ram(RamSize), m_owned(RamSize), m_scratch(ScratchSize)
    {
        reset();
    }

    void IopMemory::reset()
    {
        std::fill(m_ram.begin(), m_ram.end(), uint8_t{0});
        std::fill(m_owned.begin(), m_owned.end(), uint8_t{0});
        std::fill(m_scratch.begin(), m_scratch.end(), uint8_t{0});
        m_hardware.clear();
        m_allocations.clear();
        m_heapCursor = HeapBase;
        m_interruptStatus = 0;
        m_interruptMask = 0;
        m_interruptControl = 1;
        m_dmaStart.reset();
        m_dmaCancel.reset();
        m_admaBusy[0] = m_admaBusy[1] = false;
        spu2().reset();
    }

    uint32_t IopMemory::physicalAddress(uint32_t address) noexcept
    {
        return address & 0x1FFFFFFFu;
    }

    uint8_t IopMemory::read8(uint32_t address) const
    {
        const uint32_t phys = physicalAddress(address);
        if (phys < RamSize)
            return m_ram[phys];
        if (phys >= ScratchBase && phys < ScratchBase + ScratchSize)
            return m_scratch[phys - ScratchBase];
        const uint32_t value = readHardware32(phys & ~3u);
        return static_cast<uint8_t>(value >> ((phys & 3u) * 8u));
    }

    uint16_t IopMemory::read16(uint32_t address) const
    {
        const uint32_t phys = physicalAddress(address);
        if (phys + 1u < RamSize)
        {
            uint16_t value;
            std::memcpy(&value, m_ram.data() + phys, sizeof(value));
            return value;
        }
        if (phys >= Spu2Base && phys < Spu2End && (phys & 1u) == 0u)
        {
            uint16_t live = 0u;
            if (spu2().read16(phys - Spu2Base, live))
                return live;
        }
        return static_cast<uint16_t>(read8(address) | (static_cast<uint16_t>(read8(address + 1u)) << 8u));
    }

    uint32_t IopMemory::read32(uint32_t address) const
    {
        const uint32_t phys = physicalAddress(address);
        if ((phys & 3u) == 0u && phys + 3u < RamSize)
        {
            uint32_t value;
            std::memcpy(&value, m_ram.data() + phys, sizeof(value));
            return value;
        }
        if ((phys & 3u) == 0u && phys >= ScratchBase && phys + 3u < ScratchBase + ScratchSize)
        {
            uint32_t value;
            std::memcpy(&value, m_scratch.data() + (phys - ScratchBase), sizeof(value));
            return value;
        }
        if ((phys & 3u) == 0u && phys >= Spu2Base && phys < Spu2End)
            return static_cast<uint32_t>(read16(address)) | (static_cast<uint32_t>(read16(address + 2u)) << 16u);
        if ((phys & 3u) == 0u && isHardwareAddress(phys))
            return readHardware32(phys);

        return static_cast<uint32_t>(read8(address)) |
               (static_cast<uint32_t>(read8(address + 1u)) << 8u) |
               (static_cast<uint32_t>(read8(address + 2u)) << 16u) |
               (static_cast<uint32_t>(read8(address + 3u)) << 24u);
    }

    void IopMemory::write8(uint32_t address, uint8_t value)
    {
        const uint32_t phys = physicalAddress(address);
        if (phys < RamSize)
        {
            m_ram[phys] = value;
            markOwned(phys, sizeof(value));
            return;
        }
        if (phys >= ScratchBase && phys < ScratchBase + ScratchSize)
        {
            m_scratch[phys - ScratchBase] = value;
            return;
        }
        const uint32_t aligned = phys & ~3u;
        uint32_t current = readHardware32(aligned);
        const uint32_t shift = (phys & 3u) * 8u;
        current = (current & ~(0xFFu << shift)) | (static_cast<uint32_t>(value) << shift);
        writeHardware32(aligned, current);
    }

    void IopMemory::write16(uint32_t address, uint16_t value)
    {
        const uint32_t phys = physicalAddress(address);
        if (phys + 1u < RamSize)
        {
            std::memcpy(m_ram.data() + phys, &value, sizeof(value));
            markOwned(phys, sizeof(value));
            return;
        }
        if (phys >= Spu2Base && phys < Spu2End)
        {
            spu2DiagWrite(phys, value);
            spu2().write16(phys - Spu2Base, value);
        }
        write8(address, static_cast<uint8_t>(value));
        write8(address + 1u, static_cast<uint8_t>(value >> 8u));
    }

    void IopMemory::write32(uint32_t address, uint32_t value)
    {
        const uint32_t phys = physicalAddress(address);
        if ((phys & 3u) == 0u && phys + 3u < RamSize)
        {
            std::memcpy(m_ram.data() + phys, &value, sizeof(value));
            markOwned(phys, sizeof(value));
            return;
        }
        if ((phys & 3u) == 0u && phys >= ScratchBase && phys + 3u < ScratchBase + ScratchSize)
        {
            std::memcpy(m_scratch.data() + (phys - ScratchBase), &value, sizeof(value));
            return;
        }
        if ((phys & 3u) == 0u && phys >= Spu2Base && phys < Spu2End)
        {
            write16(address, static_cast<uint16_t>(value));
            write16(address + 2u, static_cast<uint16_t>(value >> 16u));
            return;
        }
        if ((phys & 3u) == 0u)
        {
            writeHardware32(phys, value);
            return;
        }
        write8(address, static_cast<uint8_t>(value));
        write8(address + 1u, static_cast<uint8_t>(value >> 8u));
        write8(address + 2u, static_cast<uint8_t>(value >> 16u));
        write8(address + 3u, static_cast<uint8_t>(value >> 24u));
    }

    bool IopMemory::readRam(uint32_t address, void *destination, size_t size) const
    {
        const uint32_t phys = physicalAddress(address);
        if ((!destination && size != 0u) || phys > RamSize || size > RamSize - phys)
            return false;
        if (size != 0u)
            std::memcpy(destination, m_ram.data() + phys, size);
        return true;
    }

    bool IopMemory::writeRam(uint32_t address, const void *source, size_t size)
    {
        const uint32_t phys = physicalAddress(address);
        if ((!source && size != 0u) || phys > RamSize || size > RamSize - phys)
            return false;
        if (size != 0u)
        {
            std::memcpy(m_ram.data() + phys, source, size);
            markOwned(phys, size);
        }
        return true;
    }

    bool IopMemory::zeroRam(uint32_t address, size_t size)
    {
        const uint32_t phys = physicalAddress(address);
        if (phys > RamSize || size > RamSize - phys)
            return false;
        if (size != 0u)
        {
            std::memset(m_ram.data() + phys, 0, size);
            markOwned(phys, size);
        }
        return true;
    }

    bool IopMemory::ownsRamRange(uint32_t address, size_t size) const
    {
        const uint32_t phys = physicalAddress(address);
        if (phys > RamSize || size > RamSize - phys)
            return false;
        return std::all_of(m_owned.begin() + phys, m_owned.begin() + phys + size,
                           [](uint8_t value)
                           { return value != 0u; });
    }

    void IopMemory::markOwned(uint32_t address, size_t size)
    {
        if (address > RamSize || size > RamSize - address)
            return;
        std::fill(m_owned.begin() + address, m_owned.begin() + address + size, uint8_t{1});
    }

    bool IopMemory::isHardwareAddress(uint32_t address) const
    {
        const uint32_t phys = physicalAddress(address);
        return (phys >= HardwareBase && phys < HardwareEnd) ||
               (phys >= Spu2Base && phys < Spu2End) ||
               (phys >= SifBase && phys < SifEnd);
    }

    uint32_t IopMemory::readHardware32(uint32_t address) const
    {
        const auto value = m_hardware.find(address);
        if (value != m_hardware.end())
            return value->second;
        switch (address)
        {
        case 0x1F801070u:
            return m_interruptStatus;
        case 0x1F801074u:
            return m_interruptMask;
        case 0x1F801078u:
            return m_interruptControl;
        default:
            return 0u;
        }
    }

    void IopMemory::writeHardware32(uint32_t address, uint32_t value)
    {
        switch (address)
        {
        case 0x1F801070u:
            m_interruptStatus &= value;
            return;
        case 0x1F801074u:
            m_interruptMask = value;
            return;
        case 0x1F801078u:
            m_interruptControl = value & 1u;
            return;
        default:
            break;
        }

        m_hardware[address] = value;
        if (address != kDmaSpu0Chcr && address != kDmaSpu1Chcr)
            return;
        if ((value & kDmaStart) == 0u)
        {
            // Writing CHCR without the start bit stops a running transfer (libsd does this to
            // stop a looping AutoDMA stream). Its completion interrupt must not fire later.
            const uint32_t stoppedCore = address == kDmaSpu1Chcr ? 1u : 0u;
            if (m_admaBusy[stoppedCore])
            {
                m_admaBusy[stoppedCore] = false;
                m_dmaCancel = stoppedCore ? kDmaSpu1Irq : kDmaSpu0Irq;
                if (m_dmaStart && m_dmaStart->irq == *m_dmaCancel)
                    m_dmaStart.reset();
            }
            return;
        }

        const bool secondCore = address == kDmaSpu1Chcr;
        const uint32_t coreIndex = secondCore ? 1u : 0u;
        static const bool admaEmulated = []
        {
            const char *v = std::getenv("PS2X_SPU2_ADMA"); // 0 = old behaviour (write at TSA, complete at once)
            return !(v && v[0] == '0');
        }();
        const bool autoDma = admaEmulated && (value & 1u) != 0u && spu2().admaEnabled(coreIndex);
        // AutoDMA keeps CHCR busy until the SPU2 has consumed the data; block DMA completes
        // (nearly) at once as before.
        m_hardware[address] = autoDma ? value : (value & ~kDmaStart);
        if (spu2Diag().enabled)
        {
            static uint32_t dmaLogs = 0u;
            if (dmaLogs < 200u)
            {
                ++dmaLogs;
                auto hw16 = [&](uint32_t a) -> uint32_t
                {
                    const auto it = m_hardware.find(a & ~3u);
                    const uint32_t v = it == m_hardware.end() ? 0u : it->second;
                    return (v >> ((a & 2u) * 8u)) & 0xFFFFu;
                };
                const uint32_t coreBase = 0x1F900000u + (secondCore ? 0x400u : 0u);
                const auto madr = m_hardware.find(address - 8u);
                const auto bcr = m_hardware.find(address - 4u);
                std::fprintf(stderr,
                             "[spu2:dma] core=%u chcr=%08x madr=%08x bcr=%08x tsa=%04x%04x admas=%04x attr=%04x\n",
                             secondCore ? 1u : 0u, value, madr == m_hardware.end() ? 0u : madr->second,
                             bcr == m_hardware.end() ? 0u : bcr->second, hw16(coreBase + 0x1A8u), hw16(coreBase + 0x1AAu),
                             hw16(coreBase + 0x1B0u), hw16(coreBase + 0x19Au));
            }
        }

        const uint32_t statusAddress = 0x1F900344u + (secondCore ? 0x400u : 0u);
        const uint32_t alignedStatus = statusAddress & ~3u;
        const uint32_t shift = (statusAddress & 2u) * 8u;
        uint32_t status = 0u;
        if (const auto current = m_hardware.find(alignedStatus); current != m_hardware.end())
            status = current->second;
        status |= 0x80u << shift;
        m_hardware[alignedStatus] = status;

        const uint32_t blockControlAddress = address - sizeof(uint32_t);
        uint32_t blockControl = 0u;
        if (const auto current = m_hardware.find(blockControlAddress); current != m_hardware.end())
            blockControl = current->second;
        const uint32_t wordsPerBlock = std::max<uint32_t>(blockControl & 0xFFFFu, 1u);
        const uint32_t blockCount = std::max<uint32_t>(blockControl >> 16u, 1u);
        const uint64_t transferWords = static_cast<uint64_t>(wordsPerBlock) * blockCount;
        uint64_t delayCycles = std::max<uint64_t>(transferWords * 2u, 64u);
        if ((value & 1u) != 0u) // direction: IOP RAM -> SPU2
        {
            uint32_t madr = 0u;
            if (const auto m = m_hardware.find(address - 8u); m != m_hardware.end())
                madr = m->second & (RamSize - 1u);
            const uint64_t bytes = std::min<uint64_t>(transferWords * 4u, RamSize - madr);
            if (autoDma)
            {
                // Sound data input: the SPU2 takes 4 bytes per 48 kHz frame, so the transfer
                // ends after bytes / 4 frames = bytes * 192 IOP cycles (36.864 MHz / 192 kB/s).
                // Writing it to sound RAM at TSA instead would overwrite sample data there.
                spu2().admaPush(coreIndex, m_ram.data() + madr, static_cast<uint32_t>(bytes));
                delayCycles = std::max<uint64_t>(bytes * 192u, 64u);
                m_admaBusy[coreIndex] = true;
            }
            else
            {
                spu2().dmaWrite(coreIndex, m_ram.data() + madr, static_cast<uint32_t>(bytes));
            }
        }
        m_dmaStart = DmaStart{
            secondCore ? kDmaSpu1Irq : kDmaSpu0Irq,
            delayCycles,
        };
    }

    std::optional<int> IopMemory::takeDmaCancel() noexcept
    {
        std::optional<int> result = m_dmaCancel;
        m_dmaCancel.reset();
        return result;
    }

    void IopMemory::completeDma(int irq) noexcept
    {
        const uint32_t coreIndex = irq == kDmaSpu1Irq ? 1u : (irq == kDmaSpu0Irq ? 0u : 2u);
        if (coreIndex > 1u || !m_admaBusy[coreIndex])
            return;
        m_admaBusy[coreIndex] = false;
        const uint32_t chcr = coreIndex ? kDmaSpu1Chcr : kDmaSpu0Chcr;
        if (const auto it = m_hardware.find(chcr); it != m_hardware.end())
            it->second &= ~kDmaStart;
    }

    std::optional<IopMemory::DmaStart> IopMemory::takeDmaStart() noexcept
    {
        std::optional<DmaStart> result = m_dmaStart;
        m_dmaStart.reset();
        return result;
    }

    uint32_t IopMemory::allocate(uint32_t size, uint32_t alignment, std::optional<uint32_t> fixed)
    {
        size = alignUp(std::max(size, 1u), 16u);
        alignment = std::max<uint32_t>(alignment, 4u);
        if (fixed)
        {
            const uint32_t address = *fixed;
            if (address < HeapBase || address + size > HeapLimit)
                return 0u;
            for (const auto &block : m_allocations)
                if (address < block.address + block.size && block.address < address + size)
                    return 0u;
            m_allocations.push_back({address, size});
            markOwned(address, size);
            return address;
        }

        uint32_t candidate = alignUp(m_heapCursor, alignment);
        for (;;)
        {
            bool overlap = false;
            for (const auto &block : m_allocations)
            {
                if (candidate < block.address + block.size && block.address < candidate + size)
                {
                    candidate = alignUp(block.address + block.size, alignment);
                    overlap = true;
                    break;
                }
            }
            if (!overlap)
                break;
        }
        if (candidate > HeapLimit || size > HeapLimit - candidate)
            return 0u;
        m_allocations.push_back({candidate, size});
        markOwned(candidate, size);
        m_heapCursor = std::max(m_heapCursor, candidate + size);
        return candidate;
    }

    bool IopMemory::freeAllocation(uint32_t address)
    {
        const auto block = std::find_if(m_allocations.begin(), m_allocations.end(),
                                        [&](const Allocation &candidate)
                                        { return candidate.address == address; });
        if (block == m_allocations.end())
            return false;
        std::fill(m_owned.begin() + block->address,
                  m_owned.begin() + block->address + block->size,
                  uint8_t{0});
        m_allocations.erase(block);
        return true;
    }

    uint32_t IopMemory::maxFreeMemory() const
    {
        return m_heapCursor < HeapLimit ? HeapLimit - m_heapCursor : 0u;
    }

    std::optional<IopMemory::Allocation> IopMemory::allocationContaining(uint32_t address) const
    {
        const auto block = std::find_if(m_allocations.begin(), m_allocations.end(),
                                        [&](const Allocation &candidate)
                                        {
                                            return address >= candidate.address &&
                                                   address < candidate.address + candidate.size;
                                        });
        if (block == m_allocations.end())
            return std::nullopt;
        return *block;
    }

    std::string IopMemory::readString(uint32_t address, size_t limit) const
    {
        std::string result;
        result.reserve(std::min<size_t>(limit, 64u));
        for (size_t i = 0; i < limit; ++i)
        {
            const char ch = static_cast<char>(read8(address + static_cast<uint32_t>(i)));
            if (ch == '\0')
                break;
            result.push_back(ch);
        }
        return result;
    }
}

// Host audio: fills `frames` interleaved stereo 16-bit frames at 48 kHz from the emulated SPU2.
void ps2x_spu2Mix(int16_t *out, unsigned frames)
{
    ps2x::iop::detail::spu2().mix(out, frames);
}
