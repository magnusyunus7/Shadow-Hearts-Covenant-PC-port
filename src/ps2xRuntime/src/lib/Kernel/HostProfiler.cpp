// Host-side sampling profiler (Windows only, opt-in).
//
// Set PS2X_PROFILE=<output file> before starting the runner. A background thread
// then samples the instruction pointer of the game thread (and the main/render
// thread) about every millisecond, walks its stack, and appends a histogram to <output file> every
// 10 seconds. Offsets are relative to the runner executable's load address, so
// they can be resolved with the linker map file (ps2EntryRunner.map).
//
// Diagnostic only: has no effect unless PS2X_PROFILE is set.

#include <cstdint>
#include <cstdlib>
#include <cstdio>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ps2x_prof
{
    namespace
    {
        struct Sampled
        {
            HANDLE handle = nullptr;
            const char *name = "";
            std::unordered_map<std::string, uint32_t> hist;
            uint64_t total = 0;
            uint64_t failed = 0;
        };

        void describeAddress(uint64_t addr, uintptr_t exeBase, char *out, size_t outSize)
        {
            HMODULE mod = nullptr;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(addr), &mod) &&
                mod != nullptr)
            {
                const uintptr_t modBase = reinterpret_cast<uintptr_t>(mod);
                if (modBase == exeBase)
                {
                    std::snprintf(out, outSize, "exe+0x%llx", static_cast<unsigned long long>(addr - exeBase));
                    return;
                }
                char path[MAX_PATH] = {};
                GetModuleFileNameA(mod, path, MAX_PATH);
                const char *file = path;
                for (const char *p = path; *p; ++p)
                {
                    if (*p == '\\' || *p == '/')
                    {
                        file = p + 1;
                    }
                }
                std::snprintf(out, outSize, "%s+0x%llx", file, static_cast<unsigned long long>(addr - modBase));
                return;
            }
            std::snprintf(out, outSize, "abs:0x%llx", static_cast<unsigned long long>(addr));
        }

        // Walks the suspended thread's stack and stores up to maxFrames return
        // addresses (frame 0 = current instruction). Returns the frame count.
        int unwindStack(CONTEXT ctx, uint64_t *frames, int maxFrames)
        {
            int n = 0;
#if defined(_M_X64)
            __try
            {
                for (int i = 0; i < 64 && n < maxFrames; ++i)
                {
                    if (ctx.Rip == 0)
                    {
                        break;
                    }
                    frames[n++] = ctx.Rip;
                    DWORD64 imageBase = 0;
                    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
                    if (fn == nullptr)
                    {
                        // Leaf function: return address is at [rsp].
                        ctx.Rip = *reinterpret_cast<const DWORD64 *>(ctx.Rsp);
                        ctx.Rsp += 8;
                    }
                    else
                    {
                        PVOID handlerData = nullptr;
                        DWORD64 establisher = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData,
                                         &establisher, nullptr);
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
#else
            frames[n++] = ctx.Eip;
#endif
            return n;
        }
    }

    namespace
    {
        // Extra threads (e.g. the GS drawing threads) that register themselves;
        // the sampler picks them up on its next pass.
        CRITICAL_SECTION g_extraLock;
        INIT_ONCE g_extraInit = INIT_ONCE_STATIC_INIT;
        std::vector<std::pair<HANDLE, std::string>> g_extraThreads;
        volatile LONG g_extraCount = 0;

        BOOL CALLBACK initExtraLock(PINIT_ONCE, PVOID, PVOID *)
        {
            InitializeCriticalSection(&g_extraLock);
            return TRUE;
        }
    }

    void registerCurrentThread(const char *name)
    {
        const char *outPath = std::getenv("PS2X_PROFILE");
        if (outPath == nullptr || *outPath == '\0')
            return;
        InitOnceExecuteOnce(&g_extraInit, initExtraLock, nullptr, nullptr);
        HANDLE h = nullptr;
        const DWORD access = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, access, FALSE, 0))
            return;
        EnterCriticalSection(&g_extraLock);
        g_extraThreads.emplace_back(h, name ? name : "extra");
        InterlockedIncrement(&g_extraCount);
        LeaveCriticalSection(&g_extraLock);
    }

    void start(void *gameThreadNativeHandle)
    {
        const char *outPath = std::getenv("PS2X_PROFILE");
        if (outPath == nullptr || *outPath == '\0' || gameThreadNativeHandle == nullptr)
        {
            return;
        }

        const DWORD access = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION;
        HANDLE gameHandle = nullptr;
        HANDLE mainHandle = nullptr;
        DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(gameThreadNativeHandle), GetCurrentProcess(),
                        &gameHandle, access, FALSE, 0);
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &mainHandle, access, FALSE, 0);
        if (gameHandle == nullptr)
        {
            return;
        }

        const std::string path(outPath);
        const uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

        std::thread([path, exeBase, gameHandle, mainHandle]()
                    {
            std::vector<Sampled> threads(2);
            threads[0].handle = gameHandle;
            threads[0].name = "game";
            threads[1].handle = mainHandle;
            threads[1].name = "main";

            if (FILE *f = std::fopen(path.c_str(), "w"))
            {
                std::fprintf(f, "# ps2x host profile, exeBase=0x%llx, interval=10s\n",
                             static_cast<unsigned long long>(exeBase));
                std::fclose(f);
            }

            uint32_t interval = 0;
            ULONGLONG last = GetTickCount64();
            LONG extraSeen = 0;
            for (;;)
            {
                if (g_extraCount != extraSeen)
                {
                    InitOnceExecuteOnce(&g_extraInit, initExtraLock, nullptr, nullptr);
                    EnterCriticalSection(&g_extraLock);
                    for (size_t i = static_cast<size_t>(extraSeen); i < g_extraThreads.size(); ++i)
                    {
                        Sampled extra;
                        extra.handle = g_extraThreads[i].first;
                        extra.name = _strdup(g_extraThreads[i].second.c_str()); // lives for the process
                        threads.push_back(std::move(extra));
                    }
                    extraSeen = static_cast<LONG>(g_extraThreads.size());
                    LeaveCriticalSection(&g_extraLock);
                }
                for (Sampled &t : threads)
                {
                    if (t.handle == nullptr)
                    {
                        continue;
                    }
                    if (SuspendThread(t.handle) == static_cast<DWORD>(-1))
                    {
                        ++t.failed;
                        continue;
                    }
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_FULL;
                    const BOOL ok = GetThreadContext(t.handle, &ctx);
                    uint64_t frames[48];
                    int nframes = 0;
                    if (ok)
                    {
                        nframes = unwindStack(ctx, frames, 48);
                    }
                    ResumeThread(t.handle);
                    if (!ok || nframes == 0)
                    {
                        ++t.failed;
                        continue;
                    }
                    // Key: the leaf location, then the first 6 frames inside the exe.
                    char where[MAX_PATH + 64];
                    describeAddress(frames[0], exeBase, where, sizeof(where));
                    std::string key(where);
                    key += " |";
                    int exeFrames = 0;
                    for (int i = 0; i < nframes && exeFrames < 6; ++i)
                    {
                        HMODULE mod = nullptr;
                        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                               reinterpret_cast<LPCSTR>(frames[i]), &mod) &&
                            reinterpret_cast<uintptr_t>(mod) == exeBase)
                        {
                            char buf[32];
                            std::snprintf(buf, sizeof(buf), " exe+0x%llx",
                                          static_cast<unsigned long long>(frames[i] - exeBase));
                            key += buf;
                            ++exeFrames;
                        }
                    }
                    ++t.hist[key];
                    ++t.total;
                }

                Sleep(1);

                const ULONGLONG now = GetTickCount64();
                if (now - last < 10000)
                {
                    continue;
                }
                last = now;
                ++interval;

                if (FILE *f = std::fopen(path.c_str(), "a"))
                {
                    for (Sampled &t : threads)
                    {
                        std::fprintf(f, "== interval %u thread=%s samples=%llu failed=%llu\n", interval, t.name,
                                     static_cast<unsigned long long>(t.total),
                                     static_cast<unsigned long long>(t.failed));
                        std::vector<std::pair<std::string, uint32_t>> entries(t.hist.begin(), t.hist.end());
                        std::sort(entries.begin(), entries.end(),
                                  [](const auto &a, const auto &b) { return a.second > b.second; });
                        size_t shown = 0;
                        for (const auto &e : entries)
                        {
                            if (++shown > 2000) // was 60: the long tail held ~75% of the game-thread samples
                            {
                                break;
                            }
                            std::fprintf(f, "%u %s\n", e.second, e.first.c_str());
                        }
                        t.hist.clear();
                        t.total = 0;
                        t.failed = 0;
                    }
                    std::fclose(f);
                }
            } })
            .detach();
    }
}


// ---------------------------------------------------------------------------
// Host-side memory watchpoint (Windows only, opt-in, diagnostic).
// PS2X_WATCH=<guest phys hex>,<length hex>: makes the host page(s) holding that
// guest RAM range read-only. Every write to the page is caught; writes that hit
// the watched range are logged with the writing instruction (exe offset, resolve
// with the .map file). The write is then single-stepped and the page re-protected.
// Output goes to PS2X_WATCH_LOG (default ps2x_watch.txt).
namespace ps2x_watch
{
    namespace
    {
        uintptr_t g_pageBase = 0;
        size_t g_pageLen = 0;
        uintptr_t g_watchLo = 0;
        uintptr_t g_watchHi = 0;
        uintptr_t g_rdram = 0;
        uintptr_t g_exeBase = 0;
        FILE *g_log = nullptr;
        thread_local bool t_rearm = false;
        volatile LONG g_logged = 0;
        constexpr int kMaxRips = 4096;
        uint64_t g_rips[kMaxRips] = {};
        uint32_t g_ripCounts[kMaxRips] = {};
        thread_local uintptr_t t_pendingAddr = 0;

        // First return addresses inside the exe (the writer's callers), for the log.
        int callerFrames(CONTEXT ctx, uint64_t *out, int maxOut)
        {
            int n = 0;
#if defined(_M_X64)
            __try
            {
                for (int i = 0; i < 32 && n < maxOut; ++i)
                {
                    DWORD64 imageBase = 0;
                    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
                    if (fn == nullptr)
                    {
                        ctx.Rip = *reinterpret_cast<const DWORD64 *>(ctx.Rsp);
                        ctx.Rsp += 8;
                    }
                    else
                    {
                        PVOID hd = nullptr;
                        DWORD64 ef = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &hd, &ef, nullptr);
                    }
                    if (ctx.Rip == 0)
                        break;
                    if (ctx.Rip >= g_exeBase && ctx.Rip < g_exeBase + 0x40000000ull)
                        out[n++] = ctx.Rip - g_exeBase;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
#endif
            return n;
        }

        LONG CALLBACK handler(EXCEPTION_POINTERS *info)
        {
            const DWORD code = info->ExceptionRecord->ExceptionCode;
            if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2 &&
                info->ExceptionRecord->ExceptionInformation[0] == 1)
            {
                const uintptr_t addr = static_cast<uintptr_t>(info->ExceptionRecord->ExceptionInformation[1]);
                if (addr < g_pageBase || addr >= g_pageBase + g_pageLen)
                    return EXCEPTION_CONTINUE_SEARCH;
#if defined(_M_X64)
                const uint64_t rip = info->ContextRecord->Rip;
#else
                const uint64_t rip = info->ContextRecord->Eip;
#endif
                // Log at most 4 writes per distinct writing instruction, so one busy writer
                // (e.g. the movie decoder filling a buffer) cannot use up the log.
                bool logThis = false;
                uint64_t callers[3] = {0, 0, 0};
                int ncallers = 0;
                uint64_t key = rip;
                if (addr >= g_watchLo && addr < g_watchHi && g_log)
                {
                    ncallers = callerFrames(*info->ContextRecord, callers, 3);
                    key = rip ^ (callers[0] * 0x9E3779B97F4A7C15ull) ^ (callers[1] * 0xC2B2AE3D27D4EB4Full);
                    for (int k = 0; k < kMaxRips; ++k)
                    {
                        if (g_rips[k] == key)
                        {
                            logThis = ++g_ripCounts[k] <= 4u;
                            break;
                        }
                        if (g_rips[k] == 0)
                        {
                            g_rips[k] = key;
                            g_ripCounts[k] = 1u;
                            logThis = true;
                            break;
                        }
                    }
                }
                if (logThis && InterlockedIncrement(&g_logged) <= 20000)
                {
                    std::fprintf(g_log, "write guest=%08llx rip=exe+0x%llx thread=%lu tick=%llu callers=exe+0x%llx,exe+0x%llx,exe+0x%llx",
                                 static_cast<unsigned long long>(addr - g_rdram),
                                 static_cast<unsigned long long>(rip - g_exeBase), GetCurrentThreadId(),
                                 static_cast<unsigned long long>(GetTickCount64()),
                                 static_cast<unsigned long long>(callers[0]), static_cast<unsigned long long>(callers[1]),
                                 static_cast<unsigned long long>(callers[2]));
                    t_pendingAddr = addr; // value is logged after the write completes (single-step)
                }
                DWORD old = 0;
                VirtualProtect(reinterpret_cast<void *>(g_pageBase), g_pageLen, PAGE_READWRITE, &old);
                info->ContextRecord->EFlags |= 0x100u; // trap flag: re-protect after this instruction
                t_rearm = true;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            if (code == EXCEPTION_SINGLE_STEP && t_rearm)
            {
                t_rearm = false;
                if (t_pendingAddr && g_log)
                {
                    const uintptr_t a = t_pendingAddr & ~static_cast<uintptr_t>(15);
                    uint32_t v[4] = {};
                    std::memcpy(v, reinterpret_cast<const void *>(a), sizeof(v));
                    std::fprintf(g_log, " qword@%08llx=%08x %08x %08x %08x\n",
                                 static_cast<unsigned long long>(a - g_rdram), v[0], v[1], v[2], v[3]);
                    std::fflush(g_log);
                    t_pendingAddr = 0;
                }
                DWORD old = 0;
                VirtualProtect(reinterpret_cast<void *>(g_pageBase), g_pageLen, PAGE_READONLY, &old);
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }

    // PS2X_WATCH watches guest RAM; PS2X_WATCH_VRAM=<byte offset hex>,<len hex> watches GS VRAM instead
    // (offsets in the log are then VRAM byte offsets).
    void arm(uint8_t *rdram, uint8_t *vram)
    {
        static bool armed = false;
        const char *vramSpec = std::getenv("PS2X_WATCH_VRAM");
        const bool useVram = vramSpec && *vramSpec && vram;
        const char *spec = useVram ? vramSpec : std::getenv("PS2X_WATCH");
        if (useVram)
            rdram = vram;
        if (armed || !spec || !*spec || !rdram)
            return;
        armed = true;
        unsigned long long guest = 0, len = 0x40;
        if (std::sscanf(spec, "%llx,%llx", &guest, &len) < 1 || len == 0)
            return;
        const char *logPath = std::getenv("PS2X_WATCH_LOG");
        g_log = std::fopen(logPath && *logPath ? logPath : "ps2x_watch.txt", "w");
        g_rdram = reinterpret_cast<uintptr_t>(rdram);
        g_exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        g_watchLo = g_rdram + guest;
        g_watchHi = g_watchLo + len;
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const uintptr_t page = si.dwPageSize;
        g_pageBase = g_watchLo & ~(page - 1);
        g_pageLen = ((g_watchHi + page - 1) & ~(page - 1)) - g_pageBase;
        if (g_log)
        {
            std::fprintf(g_log, "# watch guest %llx..%llx exeBase=0x%llx\n", guest, guest + len,
                         static_cast<unsigned long long>(g_exeBase));
            std::fflush(g_log);
        }
        AddVectoredExceptionHandler(1, handler);
        DWORD old = 0;
        VirtualProtect(reinterpret_cast<void *>(g_pageBase), g_pageLen, PAGE_READONLY, &old);
    }
}

#else

namespace ps2x_prof
{
    void registerCurrentThread(const char *) {}
    void start(void *)
    {
    }
}
namespace ps2x_watch
{
    void arm(uint8_t *, uint8_t *)
    {
    }
}

#endif
