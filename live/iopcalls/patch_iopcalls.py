# patch_iopcalls.py: guest library lookups cached (claude-iopcalls). Copies claude-fiopoll's IOP
# sources (src/) here and patches emulator/imports/iop_imports.cpp.
#
# When an IOP module calls a function another IRX exports (the sound driver calling libsd, about
# 24,000 calls a second in battle), IopImportRegistry::resolve walks every registered export table
# and compares names with a per-character tolower: about 0.7% of the game thread. findLibrary's
# answer depends only on the name, the version and the registered tables, so the last four answers
# are kept per thread, keyed by registry, exact name and version, and dropped as soon as any table is
# registered, released or erased (a generation counter bumped by every change to m_libraries).
# PS2X_IOP_RESOLVE_CACHE: 1 (default) = on, 0 = walk every time (as before), 2 = on and every cached
# answer compared with the walk.
# Also patch_iostep.py (iop_emulator.cpp): the instruction that ends a fast batch runs at once.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-fiopoll' / 'src', src)
f = src / 'emulator' / 'imports' / 'iop_imports.cpp'
s = f.read_text(encoding='utf-8')
assert 'claude-iopcalls' not in s

def rep(old, new, count=1):
    global s
    assert s.count(old) == count, (old, s.count(old))
    s = s.replace(old, new)

rep('''#include <algorithm>
#include <cctype>
#include <utility>
''', '''#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <utility>
''')

rep('''        std::string trimLibraryName(const char *name)''', '''        // claude-iopcalls: findLibrary answers cached (see patch_iopcalls.py).
        int resolveCacheRead()
        {
            const char *v = std::getenv("PS2X_IOP_RESOLVE_CACHE");
            const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-resolve] guest library lookups %s (PS2X_IOP_RESOLVE_CACHE=%d)@@NL@@",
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

        std::string trimLibraryName(const char *name)''')

rep('''        : m_memory(memory)
    {
    }

    void IopImportRegistry::reset()
    {
        m_libraries.clear();
    }''', '''        : m_memory(memory)
    {
        bumpLibGeneration(); // claude-iopcalls
    }

    void IopImportRegistry::reset()
    {
        m_libraries.clear();
        bumpLibGeneration(); // claude-iopcalls
    }''')

rep('''        m_libraries[physical] = std::move(library);
        return true;''', '''        m_libraries[physical] = std::move(library);
        bumpLibGeneration(); // claude-iopcalls
        return true;''')

rep('''        return m_libraries.erase(IopMemory::physicalAddress(address)) != 0u;''',
    '''        bumpLibGeneration(); // claude-iopcalls
        return m_libraries.erase(IopMemory::physicalAddress(address)) != 0u;''')

rep('''            if (library->first >= base && library->first < base + size)
                library = m_libraries.erase(library);''', '''            if (library->first >= base && library->first < base + size)
            {
                bumpLibGeneration(); // claude-iopcalls
                library = m_libraries.erase(library);
            }''')

rep('''    const IopImportRegistry::ExportLibrary *IopImportRegistry::findLibrary(std::string_view name, std::optional<uint16_t> version) const
    {
        const ExportLibrary *selected = nullptr;''', '''    const IopImportRegistry::ExportLibrary *IopImportRegistry::findLibrary(std::string_view name, std::optional<uint16_t> version) const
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
                        std::fprintf(stderr, "[iop-resolve] CHECK MISMATCH for %.*s@@NL@@", static_cast<int>(name.size()), name.data());
                    if ((t_libChecked & ((1ull << 20) - 1u)) == 0u)
                        std::fprintf(stderr, "[iop-resolve] check: %llu cached lookups compared, %llu mismatches@@NL@@",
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
        const ExportLibrary *selected = nullptr;''')
s = s.replace('@@NL@@', chr(92) + 'n')
f.write_text(s, encoding='utf-8')
import sys
sys.path.insert(0, str(here))
import patch_iostep
e = src / 'emulator' / 'iop_emulator.cpp'
t = e.read_text(encoding='utf-8')
assert 'claude-iopcalls' not in t
e.write_text(patch_iostep.patch(t), encoding='utf-8')
print('patched')
