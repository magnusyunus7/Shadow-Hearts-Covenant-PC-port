# Debug only: IOP PC histogram in the fast path (claude-cdseek's IOP emulator copy in src\).
# PS2X_IOP_PCHIST=1 counts every fast-path instruction by PC and prints the top 40 PCs every
# 2^28 instructions ("[iop-hist]"), then starts again.
from pathlib import Path

f = Path(__file__).resolve().parent / 'src' / 'emulator' / 'iop_emulator.cpp'
src = f.read_text(encoding='utf-8')
assert 'iop-hist' not in src


def sub(old, new):
    global src
    assert src.count(old) == 1, old[:60]
    src = src.replace(old, new)


sub('#include "iop_call_diag.h"\n', '''#include "iop_call_diag.h"
#include <map>
#include <vector>
#include <algorithm>
namespace iophist
{
    inline bool on()
    {
        static const bool v = [] { const char *e = std::getenv("PS2X_IOP_PCHIST"); return e && e[0] == '1'; }();
        return v;
    }
    inline uint32_t *table()
    {
        static uint32_t *t = static_cast<uint32_t *>(std::calloc((2u << 20) / 4u, sizeof(uint32_t)));
        return t;
    }
    inline uint64_t g_total = 0;
    inline void dump()
    {
        uint32_t *t = table();
        std::vector<std::pair<uint32_t, uint32_t>> v;
        for (uint32_t i = 0; i < (2u << 20) / 4u; ++i)
            if (t[i] != 0u)
                v.emplace_back(t[i], i * 4u);
        std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first > b.first; });
        std::fprintf(stderr, "[iop-hist] top PCs of %llu instructions:\\n", static_cast<unsigned long long>(g_total));
        for (size_t i = 0; i < v.size() && i < 40u; ++i)
            std::fprintf(stderr, "[iop-hist] %08x %u\\n", v[i].second, v[i].first);
        std::memset(t, 0, (2u << 20));
        g_total = 0;
    }
}
''')

sub('''                if (iopfast::g_check ? !fastExecChecked(cpu, instruction, ram, owned)
                                     : !iopfast::exec(cpu, instruction, ram, owned))
                    break;
                ++n;''', '''                if (iopfast::g_check ? !fastExecChecked(cpu, instruction, ram, owned)
                                     : !iopfast::exec(cpu, instruction, ram, owned))
                    break;
                if (iophist::on())
                {
                    ++iophist::table()[phys >> 2];
                    if (++iophist::g_total == (1ull << 28))
                        iophist::dump();
                }
                ++n;''')
f.write_text(src, encoding='utf-8')
print('patched', f)
