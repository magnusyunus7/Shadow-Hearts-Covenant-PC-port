# Debug only (claude-iophist2): IOP PC histogram in the iopfast2 loop (runPlain) of claude-iopcalls'
# IOP sources (copied to src\). PS2X_IOP_PCHIST=1 counts every fast-path instruction by address and
# every 2^28 instructions prints the top 1500 addresses ("[iop-hist]") and writes IOP RAM to
# PS2X_IOP_PCHIST_RAM (if set), then starts again.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
if (here / 'src').exists():
    shutil.rmtree(here / 'src')
shutil.copytree(here.parent / 'claude-iopcalls' / 'src', here / 'src')
f = here / 'src' / 'emulator' / 'iop_run2.h'
s = f.read_text(encoding='utf-8')
assert 'iophist2' not in s

def sub(old, new):
    global s
    assert s.count(old) == 1, old[:60]
    s = s.replace(old, new)

sub('''    // retFast: claude-iopret mode 1''', '''    namespace iophist2
    {
        inline const bool g_on = [] { const char *e = std::getenv("PS2X_IOP_PCHIST"); return e && e[0] == '1'; }();
        inline uint32_t *g_table = g_on ? static_cast<uint32_t *>(std::calloc((2u << 20) / 4u, sizeof(uint32_t))) : nullptr;
        inline uint64_t g_total = 0;
        inline uint32_t g_dumps = 0;
        __declspec(noinline) inline void dump(const uint8_t *ram)
        {
            std::vector<std::pair<uint32_t, uint32_t>> v;
            for (uint32_t i = 0; i < (2u << 20) / 4u; ++i)
                if (g_table[i] != 0u)
                    v.emplace_back(g_table[i], i * 4u);
            std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first > b.first; });
            std::fprintf(stderr, "[iop-hist] dump %u: top PCs of %llu instructions@@NL@@", g_dumps,
                         static_cast<unsigned long long>(g_total));
            for (size_t i = 0; i < v.size() && i < 1500u; ++i)
                std::fprintf(stderr, "[iop-hist] %08x %u@@NL@@", v[i].second, v[i].first);
            if (const char *path = std::getenv("PS2X_IOP_PCHIST_RAM"))
            {
                char name[512];
                std::snprintf(name, sizeof(name), "%s.%u.bin", path, g_dumps);
                if (FILE *out = std::fopen(name, "wb"))
                {
                    std::fwrite(ram, 1, 2u << 20, out);
                    std::fclose(out);
                }
            }
            std::memset(g_table, 0, 2u << 20);
            g_total = 0;
            ++g_dumps;
        }
    }

    // retFast: claude-iopret mode 1''')
sub('''            uint32_t instruction;
            std::memcpy(&instruction, ram + iphys, 4);
            if (instruction == 0x03E00008u)''', '''            uint32_t instruction;
            std::memcpy(&instruction, ram + iphys, 4);
            if constexpr (!Log)
            {
                if (iophist2::g_on)
                {
                    ++iophist2::g_table[iphys >> 2];
                    if (++iophist2::g_total == (1ull << 28))
                        iophist2::dump(ram);
                }
            }
            if (instruction == 0x03E00008u)''')
s = s.replace('@@NL@@', chr(92) + 'n')
if '#include <algorithm>' not in s:
    s = '#include <algorithm>\n#include <vector>\n#include <cstdio>\n#include <cstdlib>\n' + s
f.write_text(s, encoding='utf-8')
print('patched', f)
