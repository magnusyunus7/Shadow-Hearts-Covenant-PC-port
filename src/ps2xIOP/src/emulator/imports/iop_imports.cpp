#include "iop_imports.h"

#include "../core/iop_memory.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint32_t kImportMagic = 0x41E00000u;
        constexpr uint32_t kExportMagic = 0x41C00000u;

        bool equalsIgnoreCase(std::string_view lhs, std::string_view rhs)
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

        // claude-iopcalls: findLibrary answers cached (see patch_iopcalls.py).
        int resolveCacheRead()
        {
            const char *v = std::getenv("PS2X_IOP_RESOLVE_CACHE");
            const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-resolve] guest library lookups %s (PS2X_IOP_RESOLVE_CACHE=%d)\n",
                         mode == 0 ? "walk every table (as before)" : mode == 2 ? "cached, with check" : "cached", mode);
            return mode;
        }
        const int g_resolveCache = resolveCacheRead();
        std::atomic<uint64_t> g_libGeneration{1u};
        void bumpLibGeneration() { g_libGeneration.fetch_add(1u, std::memory_order_relaxed); }
        struct LibCacheEntry
        {
            const void *owner = nullptr;
            uint64_t generation = 0u;
            bool hasVersion = false;
            uint16_t version = 0u;
            std::string name;
            const void *library = nullptr;
        };
        thread_local LibCacheEntry t_libCache[4];
        thread_local uint32_t t_libCacheNext = 0u;
        thread_local uint64_t t_libChecked = 0u, t_libBad = 0u;

        std::string trimLibraryName(const char *name)
        {
            size_t length = 0u;
            while (length < 8u && name[length] != '\0')
                ++length;
            return std::string(name, length);
        }
    }

    IopImportRegistry::IopImportRegistry(IopMemory &memory) noexcept
        : m_memory(memory)
    {
        bumpLibGeneration(); // claude-iopcalls
    }

    void IopImportRegistry::reset()
    {
        m_libraries.clear();
        bumpLibGeneration(); // claude-iopcalls
    }

    std::optional<IopImportCall> IopImportRegistry::decode(uint32_t pc) const
    {
        if (m_memory.read32(pc) != 0x03E00008u)
            return std::nullopt;
        const uint32_t delay = m_memory.read32(pc + 4u);
        if ((delay & 0xFFFF0000u) != 0x24000000u)
            return std::nullopt;

        const uint32_t physicalPc = IopMemory::physicalAddress(pc);
        const uint32_t searchBegin = physicalPc > 0x10000u ? physicalPc - 0x10000u : 0u;
        for (uint32_t candidate = physicalPc & ~3u; candidate >= searchBegin + 20u; candidate -= 4u)
        {
            const uint32_t table = candidate - 20u;
            if (m_memory.read32(table) != kImportMagic)
            {
                if (candidate == searchBegin + 20u)
                    break;
                continue;
            }

            char name[9]{};
            for (uint32_t i = 0; i < 8u; ++i)
                name[i] = static_cast<char>(m_memory.read8(table + 12u + i));
            const uint32_t stubs = table + 20u;
            if (physicalPc < stubs || ((physicalPc - stubs) & 7u) != 0u)
                continue;

            bool valid = false;
            for (uint32_t stub = stubs;
                 stub + 7u < IopMemory::RamSize && stub <= physicalPc;
                 stub += 8u)
            {
                const uint32_t first = m_memory.read32(stub);
                const uint32_t second = m_memory.read32(stub + 4u);
                if (first == 0u && second == 0u)
                    break;
                if (stub == physicalPc)
                {
                    valid = true;
                    break;
                }
            }
            if (valid)
            {
                return IopImportCall{
                    trimLibraryName(name),
                    static_cast<uint16_t>(delay & 0xFFFFu),
                    m_memory.read16(table + 8u),
                };
            }
        }
        return std::nullopt;
    }

    bool IopImportRegistry::registerExportTable(uint32_t address)
    {
        const uint32_t physical = IopMemory::physicalAddress(address);
        if (physical + 20u > IopMemory::RamSize ||
            m_memory.read32(physical) != kExportMagic)
            return false;

        char name[9]{};
        for (uint32_t i = 0; i < 8u; ++i)
            name[i] = static_cast<char>(m_memory.read8(physical + 12u + i));

        ExportLibrary library;
        library.tableAddress = physical;
        library.version = m_memory.read16(physical + 8u);
        library.name = trimLibraryName(name);
        for (uint32_t cursor = physical + 20u; cursor + 3u < IopMemory::RamSize; cursor += 4u)
        {
            const uint32_t function = m_memory.read32(cursor);
            if (function == 0u)
                break;
            library.functions.push_back(function);
            if (library.functions.size() > 1024u)
                return false;
        }
        m_libraries[physical] = std::move(library);
        bumpLibGeneration(); // claude-iopcalls
        return true;
    }

    bool IopImportRegistry::releaseExportTable(uint32_t address)
    {
        bumpLibGeneration(); // claude-iopcalls
        return m_libraries.erase(IopMemory::physicalAddress(address)) != 0u;
    }

    const IopImportRegistry::ExportLibrary *IopImportRegistry::findLibrary(std::string_view name, std::optional<uint16_t> version) const
    {
        // claude-iopcalls: the walk below, its answer cached until the tables change.
        auto walk = [&]() -> const ExportLibrary *
        {
            const ExportLibrary *selected = nullptr;
            for (const auto &[address, library] : m_libraries)
            {
                (void)address;
                if (!equalsIgnoreCase(library.name, name) ||
                    (version && (library.version >> 8u) != (*version >> 8u)))
                    continue;
                if (!selected || library.version > selected->version)
                    selected = &library;
            }
            return selected;
        };
        if (g_resolveCache != 0)
        {
            const uint64_t generation = g_libGeneration.load(std::memory_order_relaxed);
            const bool hasVersion = version.has_value();
            const uint16_t wantVersion = hasVersion ? *version : uint16_t{0};
            for (const LibCacheEntry &e : t_libCache)
            {
                if (e.owner != this || e.generation != generation || e.hasVersion != hasVersion ||
                    e.version != wantVersion || e.name != name)
                    continue;
                const ExportLibrary *hit = static_cast<const ExportLibrary *>(e.library);
                if (g_resolveCache == 2)
                {
                    const ExportLibrary *slow = walk();
                    ++t_libChecked;
                    if (slow != hit && ++t_libBad <= 20u)
                        std::fprintf(stderr, "[iop-resolve] CHECK MISMATCH for %.*s\n", static_cast<int>(name.size()), name.data());
                    if ((t_libChecked & ((1ull << 20) - 1u)) == 0u)
                        std::fprintf(stderr, "[iop-resolve] check: %llu cached lookups compared, %llu mismatches\n",
                                     static_cast<unsigned long long>(t_libChecked), static_cast<unsigned long long>(t_libBad));
                }
                return hit;
            }
            const ExportLibrary *found = walk();
            LibCacheEntry &e = t_libCache[t_libCacheNext++ & 3u];
            e.owner = this;
            e.generation = generation;
            e.hasVersion = hasVersion;
            e.version = wantVersion;
            e.name.assign(name.data(), name.size());
            e.library = found;
            return found;
        }
        const ExportLibrary *selected = nullptr;
        for (const auto &[address, library] : m_libraries)
        {
            (void)address;
            if (!equalsIgnoreCase(library.name, name) ||
                (version && (library.version >> 8u) != (*version >> 8u)))
                continue;
            // LOADCORE links by major version; a newer minor supersedes older exports.
            if (!selected || library.version > selected->version)
                selected = &library;
        }
        return selected;
    }

    uint32_t IopImportRegistry::findTable(std::string_view library, std::optional<uint16_t> version) const
    {
        const ExportLibrary *found = findLibrary(library, version);
        return found ? found->tableAddress : 0u;
    }

    uint32_t IopImportRegistry::resolve(std::string_view library, uint16_t ordinal, std::optional<uint16_t> version) const
    {
        const ExportLibrary *found = findLibrary(library, version);
        if (!found || ordinal >= found->functions.size())
            return 0u;
        return found->functions[ordinal];
    }

    int32_t IopImportRegistry::setRebootTimeLibraryHandlingMode(uint32_t address, uint32_t mode)
    {
        constexpr int32_t kLibraryNotFound = -213;
        constexpr int32_t kIllegalLibrary = -214;

        if (address == 0u)
            return kIllegalLibrary;
        const uint32_t physical = IopMemory::physicalAddress(address);
        if (physical + 12u > IopMemory::RamSize)
            return kLibraryNotFound;

        const bool registered = m_libraries.find(physical) != m_libraries.end();
        if (!registered && m_memory.read32(physical) != kExportMagic)
            return kLibraryNotFound;

        const uint16_t oldMode = m_memory.read16(physical + 10u);
        m_memory.write16(physical + 10u, static_cast<uint16_t>((oldMode & ~6u) | (mode & 6u)));
        return 0;
    }

    void IopImportRegistry::eraseRange(uint32_t base, uint32_t size)
    {
        for (auto library = m_libraries.begin(); library != m_libraries.end();)
        {
            if (library->first >= base && library->first < base + size)
            {
                bumpLibGeneration(); // claude-iopcalls
                library = m_libraries.erase(library);
            }
            else
                ++library;
        }
    }
}
