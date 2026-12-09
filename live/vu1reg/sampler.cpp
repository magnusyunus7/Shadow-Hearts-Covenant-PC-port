// sampler.exe <out.txt> <exe> [args...]: starts exe, samples its main thread's RIP about every
// 100 us (SuspendThread/GetThreadContext) until it exits, writes "count rip-offset-from-image-base".
#include <windows.h>
#include <cstdio>
#include <map>
#include <string>
int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    std::string cmd;
    for (int i = 2; i < argc; ++i) { if (i > 2) cmd += ' '; cmd += '"'; cmd += argv[i]; cmd += '"'; }
    STARTUPINFOA si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi))
        return 3;
    CONTEXT ctx0{}; ctx0.ContextFlags = CONTEXT_FULL;
    GetThreadContext(pi.hThread, &ctx0);
    // image base from the PEB (rdx at process start points to the PEB on x64)
    ULONG_PTR base = 0; SIZE_T got = 0;
    ReadProcessMemory(pi.hProcess, reinterpret_cast<void *>(ctx0.Rdx + 0x10), &base, sizeof(base), &got);
    ResumeThread(pi.hThread);
    timeBeginPeriod(1);
    std::map<ULONG_PTR, unsigned> hist;
    unsigned total = 0;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f);
    while (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT)
    {
        if (SuspendThread(pi.hThread) != (DWORD)-1)
        {
            CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(pi.hThread, &c)) { ++hist[c.Rip - base]; ++total; }
            ResumeThread(pi.hThread);
        }
        QueryPerformanceCounter(&t0);
        do { YieldProcessor(); QueryPerformanceCounter(&t1); } while ((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart < 100);
    }
    FILE *o = std::fopen(argv[1], "w");
    std::fprintf(o, "# base %llx samples %u\n", (unsigned long long)base, total);
    for (auto &[rip, n] : hist) std::fprintf(o, "%u %llx\n", n, (unsigned long long)rip);
    std::fclose(o);
    return 0;
}
