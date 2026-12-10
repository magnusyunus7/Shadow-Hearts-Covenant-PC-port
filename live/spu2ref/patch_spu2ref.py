# patch_spu2ref.py: the SPU2 instance found without a start-up check, and the IOP library-id test
# inlined (claude-spu2ref). Writes this folder's src/ from claude-libid's IOP sources; iop_spu2.h and
# iop_emulator.cpp change, so iop_emulator.obj and iop_memory.obj are both rebuilt (both include
# iop_spu2.h, and the linker keeps one copy of its inline functions).
#
# spu2() returned a function-local `static Spu2 instance;`. Spu2 has a constructor, so MSVC guards it
# with a thread-safe start-up check (a thread-local read and a compare) on every call, and spu2() runs
# on every SPU2 register access by the sound CPU and every EE checkpoint: 1.2% of the game thread.
# The first call still goes through that static (the same object, built at the same moment) and then
# stores its address in an atomic pointer; later calls load the pointer (a plain move on x86).
# PS2X_SPU2_REF=0: every call goes through the static as before (with one more call layer).
#
# libIs() (claude-libid) kept its check-mode branch, so MSVC did not inline it into the 22 tests of
# an import call (0.6%). The default mode now compares the id inline; modes 0 and 2 run the old body.
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-libid' / 'src', src)


def sub(path, old, new):
    s = path.read_text(encoding='utf-8')
    assert s.count(old) == 1, (path.name, old[:80])
    path.write_text(s.replace(old, new), encoding='utf-8')


spu = src / 'emulator' / 'core' / 'iop_spu2.h'
assert 'claude-spu2ref' not in spu.read_text(encoding='utf-8')
sub(spu, '#include <array>\n', '#include <array>\n#include <atomic> // claude-spu2ref\n')
sub(spu, '''    // The one SPU2 of the emulated IOP.
    inline Spu2 &spu2()
    {
        static Spu2 instance;
        return instance;
    }''', '''    // The one SPU2 of the emulated IOP.
    // claude-spu2ref: the first call builds the instance through the function-local static as before
    // and keeps its address; later calls read the address instead of passing the static's thread-safe
    // start-up check. PS2X_SPU2_REF=0: always through the static.
    inline std::atomic<Spu2 *> g_spu2Ref{nullptr};
    __declspec(noinline) inline Spu2 &spu2Slow()
    {
        static Spu2 instance;
        static const bool keep = []
        {
            const char *e = std::getenv("PS2X_SPU2_REF");
            const bool on = !(e && e[0] == '0');
            std::fprintf(stderr, "[spu2ref] SPU2 instance kept after the first call: %s (PS2X_SPU2_REF=%d)\\n",
                         on ? "on" : "off", on ? 1 : 0);
            return on;
        }();
        if (keep)
            g_spu2Ref.store(&instance, std::memory_order_release);
        return instance;
    }
    __forceinline Spu2 &spu2()
    {
        if (Spu2 *p = g_spu2Ref.load(std::memory_order_acquire))
            return *p;
        return spu2Slow();
    }''')

emu = src / 'emulator' / 'iop_emulator.cpp'
sub(emu, '''        inline bool libIs(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 0)''', '''        __declspec(noinline) bool libIsSlow(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 0)''')
s = emu.read_text(encoding='utf-8')
end = '''            return same;
        }
'''
i = s.index('bool libIsSlow(')
j = s.index(end, i) + len(end)
s = s[:j] + '''        // claude-spu2ref: the default mode's test inline; modes 0 and 2 run the body above.
        __forceinline bool libIs(IopLib lib, std::string_view name, IopLib want, std::string_view wantName)
        {
            if (libIdMode == 1)
                return lib == want;
            return libIsSlow(lib, name, want, wantName);
        }
''' + s[j:]
emu.write_text(s, encoding='utf-8')
print('wrote', src)
