// claude-logasync: log lines go to disk from their own thread.
//
// stdout and stderr are redirected to run.log by the launcher, and every line was written to the file by
// the thread that logged it. When Windows was slow to take a write, the game thread or the main thread
// (the one that shows the picture) stopped with it: 46 s of the main thread and 12 s of the game thread
// in the user's 39 minutes of 2026-12-10, up to 4.8 s in 10 s. Here both streams go to a pipe in memory
// and a thread copies it to the file. Only when the stream is a file; PS2X_LOG_ASYNC=0 = as before.
//
// Nothing the program printed is lost when it ends: the rest of the pipe is written when the process
// exits (TLS callback: exit, _Exit, ExitProcess), aborts or crashes. Only a kill from outside can lose
// the lines of the last moment.
// PS2X_LOG_ASYNC_SLOW_MS=n (test): every file write takes n ms longer.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <io.h>

namespace
{
    constexpr DWORD kPipeBytes = 1u << 20; // at 3 KB of log a second, minutes of it

    struct Stream
    {
        HANDLE file = nullptr; // the log file (our own duplicate)
        HANDLE read = nullptr; // the pipe's read end
        HANDLE write = nullptr; // and its write end (our own duplicate)
        DWORD slowMs = 0;
        volatile DWORD held = 0; // bytes of buffer taken from the pipe and not yet in the file
        char buffer[1u << 16];
    };
    Stream g_streams[2];
    int g_count = 0;
    LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;

    void toFile(const Stream &s, const char *data, DWORD n)
    {
        while (n != 0u)
        {
            DWORD done = 0;
            if (!WriteFile(s.file, data, n, &done, nullptr) || done == 0u)
                return; // disk full or the like: drop the text, keep emptying the pipe
            data += done;
            n -= done;
        }
    }

    DWORD WINAPI copyThread(void *arg)
    {
        Stream &s = *static_cast<Stream *>(arg);
        DWORD n = 0;
        while (ReadFile(s.read, s.buffer, sizeof(s.buffer), &n, nullptr))
        {
            s.held = n;
            if (s.slowMs != 0u)
                Sleep(s.slowMs);
            toFile(s, s.buffer, n);
            s.held = 0;
        }
        return 0;
    }

    // Crash or abort: the copy threads still run; give them up to two seconds. FlushFileBuffers on a
    // pipe returns when the other end has read everything. (PeekNamedPipe cannot be used here: it waits
    // for the copy thread's pending read.) It runs in a thread so that it can be given up.
    DWORD WINAPI flushThread(void *)
    {
        for (int k = 0; k < g_count; ++k)
            FlushFileBuffers(g_streams[k].write);
        return 0;
    }

    void waitEmpty()
    {
        const HANDLE thread = CreateThread(nullptr, 0, flushThread, nullptr, 0, nullptr);
        if (thread == nullptr || WaitForSingleObject(thread, 1000) != WAIT_OBJECT_0)
            return;
        for (int k = 0; k < g_count; ++k)
            for (int i = 0; i < 100 && g_streams[k].held != 0u; ++i)
                Sleep(10);
        Sleep(10); // a block the copy thread has read but not yet marked
    }

    LONG WINAPI onCrash(EXCEPTION_POINTERS *info)
    {
        waitEmpty();
        return g_previousFilter ? g_previousFilter(info) : EXCEPTION_CONTINUE_SEARCH;
    }

    void onAbort(int)
    {
        std::fflush(stdout);
        std::fflush(stderr);
        waitEmpty(); // returning lets abort() go on
    }

    // Process exit: Windows has already ended the copy threads, so nothing else reads the pipes.
    void drainAtExit()
    {
        static char buffer[1u << 14];
        for (int k = 0; k < g_count; ++k)
        {
            DWORD left = 0, n = 0;
            if (g_streams[k].held != 0u)
                toFile(g_streams[k], g_streams[k].buffer, g_streams[k].held);
            while (PeekNamedPipe(g_streams[k].read, nullptr, 0, nullptr, &left, nullptr) && left != 0u &&
                   ReadFile(g_streams[k].read, buffer, left < sizeof(buffer) ? left : sizeof(buffer), &n, nullptr) && n != 0u)
                toFile(g_streams[k], buffer, n);
        }
    }

    bool sameFile(HANDLE a, HANDLE b)
    {
        BY_HANDLE_FILE_INFORMATION x{}, y{};
        return GetFileInformationByHandle(a, &x) && GetFileInformationByHandle(b, &y) &&
               x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh &&
               x.nFileIndexLow == y.nFileIndexLow;
    }

    // Sends file descriptor fd (1 and/or 2) through a new pipe. Leaves everything as it was on failure.
    bool redirect(const int *fds, int count, HANDLE file, DWORD slowMs)
    {
        Stream &s = g_streams[g_count];
        HANDLE read = nullptr, write = nullptr, own = nullptr, ownWrite = nullptr;
        const HANDLE self = GetCurrentProcess();
        if (!DuplicateHandle(self, file, self, &own, 0, FALSE, DUPLICATE_SAME_ACCESS))
            return false;
        if (!CreatePipe(&read, &write, nullptr, kPipeBytes))
        {
            CloseHandle(own);
            return false;
        }
        if (!DuplicateHandle(self, write, self, &ownWrite, 0, FALSE, DUPLICATE_SAME_ACCESS))
        {
            CloseHandle(own);
            CloseHandle(read);
            CloseHandle(write);
            return false;
        }
        s.file = own;
        s.read = read;
        s.write = ownWrite;
        s.slowMs = slowMs;
        const HANDLE thread = CreateThread(nullptr, 0, copyThread, &s, 0, nullptr);
        const int wfd = thread ? _open_osfhandle(reinterpret_cast<intptr_t>(write), _O_TEXT) : -1;
        if (wfd < 0)
        {
            CloseHandle(write);
            CloseHandle(ownWrite); // ends the thread, if there is one
            return false;
        }
        CloseHandle(thread);
        ++g_count;
        for (int i = 0; i < count; ++i)
        {
            std::fflush(fds[i] == 1 ? stdout : stderr);
            if (_dup2(wfd, fds[i]) == 0)
                SetStdHandle(fds[i] == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE,
                             reinterpret_cast<HANDLE>(_get_osfhandle(fds[i])));
        }
        _close(wfd);
        return true;
    }

    bool start()
    {
        char v[16] = {};
        if (GetEnvironmentVariableA("PS2X_LOG_ASYNC", v, sizeof(v)) != 0u && v[0] == '0')
            return false;
        char ms[16] = {};
        const DWORD slow = GetEnvironmentVariableA("PS2X_LOG_ASYNC_SLOW_MS", ms, sizeof(ms)) != 0u ? std::strtoul(ms, nullptr, 10) : 0ul;
        const HANDLE out = reinterpret_cast<HANDLE>(_get_osfhandle(1));
        const HANDLE err = reinterpret_cast<HANDLE>(_get_osfhandle(2));
        const auto isFile = [](HANDLE h)
        { return h != nullptr && h != INVALID_HANDLE_VALUE && h != reinterpret_cast<HANDLE>(-2) && GetFileType(h) == FILE_TYPE_DISK; };
        const bool outFile = isFile(out), errFile = isFile(err);
        static const int both[2] = {1, 2};
        if (outFile && errFile && sameFile(out, err))
            redirect(both, 2, err, slow);
        else
        {
            if (errFile)
                redirect(&both[1], 1, err, slow);
            if (outFile)
                redirect(&both[0], 1, out, slow);
        }
        if (g_count == 0)
            return false;
        g_previousFilter = SetUnhandledExceptionFilter(onCrash);
        std::signal(SIGABRT, onAbort);
        std::fprintf(stderr, "[log] written by its own thread (%d stream%s; PS2X_LOG_ASYNC=0 = by the thread that logs)\n",
                     g_count, g_count == 1 ? "" : "s");
        char test[16] = {}; // test: PS2X_LOG_ASYNC_TEST=exit|crash|abort prints a thousand lines and ends that way
        if (GetEnvironmentVariableA("PS2X_LOG_ASYNC_TEST", test, sizeof(test)) != 0u)
        {
            for (int i = 1; i <= 1000; ++i)
                std::fprintf(stderr, "[log] test line %d\n", i);
            if (!std::strcmp(test, "crash"))
                *static_cast<volatile int *>(nullptr) = 1;
            if (!std::strcmp(test, "abort"))
                std::abort();
            if (!std::strcmp(test, "exit"))
                std::_Exit(0);
        }
        return true;
    }

    const bool g_started = start();

    void NTAPI onTls(PVOID, DWORD reason, PVOID)
    {
        if (reason == DLL_PROCESS_DETACH)
            drainAtExit();
    }
}

#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:shc_log_async_tls")
#pragma const_seg(".CRT$XLY")
extern "C" const PIMAGE_TLS_CALLBACK shc_log_async_tls = onTls;
#pragma const_seg()
