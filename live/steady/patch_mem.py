# PS2_MEMORY.cpp for claude-steady: claude-rtsmooth's, with PS2X_MTVU_PRIORITY = Windows thread
# priority of the VIF1/VU1/GIF worker (e.g. 1 = above normal, 2 = highest), the limit in busy scenes.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-rtsmooth' / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')
assert 'claude-steady' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''#include "ThreadNaming.h"
''', '''#include "ThreadNaming.h"
// claude-steady: thread priority without windows.h (raylib names clash with it).
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);
''')
sub('''            ThreadNaming::SetCurrentThreadName("MTVUThread");
''', '''            ThreadNaming::SetCurrentThreadName("MTVUThread");
            if (const char *p = std::getenv("PS2X_MTVU_PRIORITY"); p && *p) // claude-steady
            {
                const int priority = std::atoi(p);
                const int ok = SetThreadPriority(GetCurrentThread(), priority);
                std::fprintf(stderr, "[mtvu] worker thread priority %d (%s)@@N@@", priority, ok ? "set" : "failed");
            }
'''.replace('@@N@@', chr(92) + 'n'))
(here / 'PS2_MEMORY.cpp').write_text(src, encoding='utf-8')
print('patched')
