"""patch_prio.py: PS2_MEMORY.cpp (from claude-gamefast) with a raised priority for the few threads everything else waits for: the game
thread, the VU1 worker, the GIF thread and the VU1 helpers.
In a heavy scene the game keeps about 13 of 16 processor threads busy, and other programs want some too. Windows gives all of them
equal turns; when one of these few waits for its turn, the whole picture waits.
PS2X_THREAD_PRIORITY=0: as before. 1 or 2: above normal or highest. Not set: 2, or 0 on a processor with fewer than 8 threads (not
tested there). Raising the GS worker or the whole process as well was tried and added nothing clear."""
from pathlib import Path
here=Path(__file__).resolve().parent; work=here.parent
s=(work/'claude-gamefast'/'PS2_MEMORY.cpp').read_bytes().decode('utf-8').replace('\r\n','\n')
for a,b in [
 ('extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);\n',
  '''extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);

// claude-prio: the few threads the whole picture waits for run before the many drawing helpers and other programs.
static void raiseThread()
{
    static const int level = []
    {
        const unsigned hw = std::thread::hardware_concurrency();
        int n = hw < 8u ? 0 : 2; // few cores: the drawing helpers need their turns too
        if (const char *p = std::getenv("PS2X_THREAD_PRIORITY"); p && *p)
            n = std::clamp(std::atoi(p), 0, 2);
        std::fprintf(stderr, "[priority] main threads %+d (%u processor threads)\\n", n, hw);
        return n;
    }();
    if (level > 0)
        SetThreadPriority(GetCurrentThread(), level);
}
'''),
 ('            ThreadNaming::SetCurrentThreadName("GSFrontThread");\n','            ThreadNaming::SetCurrentThreadName("GSFrontThread");\n            raiseThread();\n'),
 ('            ThreadNaming::SetCurrentThreadName("MTVUThread");\n','            ThreadNaming::SetCurrentThreadName("MTVUThread");\n            raiseThread();\n'),
 ('    ThreadNaming::SetCurrentThreadName(name);\n    static char names','    ThreadNaming::SetCurrentThreadName(name);\n    raiseThread();\n    static char names'),
 ('        void submit(MtvuJob &&job)\n        {\n','''        void submit(MtvuJob &&job)
        {
            static thread_local bool raised = false;
            if (!raised) // the game thread
            {
                raised = true;
                raiseThread();
            }
'''),
]:
    assert s.count(a)==1,(s.count(a),a); s=s.replace(a,b)
(here/'PS2_MEMORY.cpp').write_bytes(s.encode('utf-8')); print('patched')
