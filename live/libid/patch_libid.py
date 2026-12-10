# patch_libid.py: IOP import calls find their handler by a library id, not a chain of name compares
# (claude-libid). Writes this folder's src/ from claude-hotstatic's IOP sources; only
# iop_emulator.cpp changes.
#
# dispatchImportInner tried the handlers in a fixed order, testing iequals(call.library, "sysmem"),
# then "cdvdman", ... "heaplib": up to 25 case-insensitive compares per import call (iequals was ~1%
# of the game thread). The library name is now classified once per call (ASCII lower case, then the
# same names), and each test compares the id. The names are distinct, so `id == X` is true exactly
# when iequals(call.library, "X") is: the same handler is chosen in the same order.
#
# PS2X_IOP_LIB_ID=0: the name compares (hotstatic). =2: check mode: both, compared at every test
# ("[iop-libid] check ...").
import re
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-hotstatic' / 'src', src)
f = src / 'emulator' / 'iop_emulator.cpp'
s = f.read_text(encoding='utf-8')
assert 'claude-libid' not in s

start = s.index('        ImportDisposition dispatchImportInner(const IopImportCall &call, CpuState &cpu)\n')
end = s.index('            const uint32_t target = imports.resolve(call.library, call.ordinal, call.version);', start)
body = s[start:end]
names = []
def repl(m):
    n = m.group(1)
    if n not in names:
        names.append(n)
    return f'libIs(lib, call.library, IopLib::{n}, "{n}")'
body, k = re.subn(r'iequals\(call\.library, "(\w+)"\)', repl, body)
assert 'iequals' not in body and k >= 20, k
assert all(n == n.lower() and len(n) <= 15 for n in names), names
print(len(names), 'libraries,', k, 'tests:', ' '.join(names))
head = '''        ImportDisposition dispatchImportInner(const IopImportCall &call, CpuState &cpu)
        {
            // claude-libid: the library classified once (see patch_libid.py).
            const IopLib lib = libIdMode != 0 ? classifyLib(call.library) : IopLib::None;
'''
old_head = '''        ImportDisposition dispatchImportInner(const IopImportCall &call, CpuState &cpu)
        {
'''
assert body.startswith(old_head)
body = head + body[len(old_head):]
s = s[:start] + body + s[end:]

# The id, the classifier and the test, after iequals (in ps2x::iop::detail's anonymous namespace).
enum = ', '.join(names)
cases = {}
for n in names:
    cases.setdefault(len(n), []).append(n)
sw = []
for ln in sorted(cases):
    sw.append(f'            case {ln}:')
    for n in cases[ln]:
        sw.append(f'                if (std::memcmp(low, "{n}", {ln}) == 0) return IopLib::{n};')
    sw.append('                break;')
helper = '''
        // claude-libid: see patch_libid.py.
        enum class IopLib : uint8_t { None, ''' + enum + ''' };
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
''' + '\n'.join(sw) + '''
            default:
                break;
            }
            return IopLib::None;
        }
        int libIdModeRead()
        {
            const char *v = std::getenv("PS2X_IOP_LIB_ID");
            const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
            std::fprintf(stderr, "[iop-libid] import handlers found by library id: %s (PS2X_IOP_LIB_ID=%d)\\n",
                         m == 0 ? "off, name compares" : (m == 2 ? "on, checked against the name compares" : "on"), m);
            return m;
        }
        const int libIdMode = libIdModeRead();
        uint64_t g_libIdChecks = 0, g_libIdBad = 0;
        inline bool libIs(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 0)
                return iequals(name, wantName);
            const bool same = lib == want;
            if (libIdMode == 2)
            {
                ++g_libIdChecks;
                if (same != iequals(name, wantName) && ++g_libIdBad <= 20u)
                    std::fprintf(stderr, "[iop-libid] check MISMATCH %.*s vs %.*s\\n", static_cast<int>(name.size()), name.data(),
                                 static_cast<int>(wantName.size()), wantName.data());
                if ((g_libIdChecks & ((1ull << 22) - 1u)) == 0u)
                    std::fprintf(stderr, "[iop-libid] check %llu tests, %llu mismatches\\n",
                                 static_cast<unsigned long long>(g_libIdChecks), static_cast<unsigned long long>(g_libIdBad));
            }
            return same;
        }
'''
anchor = '''            return same;
        }

    }
'''
assert s.count(anchor) == 1
s = s.replace(anchor, '''            return same;
        }
''' + helper + '''
    }
''')
f.write_text(s, encoding='utf-8')
print('wrote', f)
