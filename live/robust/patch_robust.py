# patch_robust.py: copies, with fixes, of four sources (all old behaviour back with PS2X_ROBUST_OLD=1).
#  gpu_replay.cpp         (vulkan-prototype\batched) a failed Vulkan draw ended the program with quick_exit(72)
#                         and the window just vanished; now one "[fatal]" stderr line and a message box first,
#                         same exit code 72
#  ps2_runtime_fusion.cpp (claude-safety's) a C++ exception on the game thread closed the window without a
#                         word; now one "[fatal]" stderr line and a message box first, then as before (no box
#                         when the window was being closed anyway)
#  ps2_pad.cpp            (claude-stickfix's) raylib stops reading input while the window is minimized
#                         (PollInputEvents waits in glfwWaitEvents), so the pad state of that moment stayed
#                         held for the game, which keeps running; now a neutral pad while minimized and for
#                         0.25 s after it is restored (the pad script still presses its buttons)
#  LibC.cpp               (claude-safety's) vsprintf cut every text at 255 characters, a guard not tied to any
#                         buffer; now the size of the caller's own buffer: 64 bytes for the two callers in the
#                         main program, 512 for the OPENING overlay's text window (the only other caller)
# PS2X_ERROR_BOX=0: the "[fatal]" line without the message box (unattended runs).
# usage: patch_robust.py
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent


def read(p):
    return Path(p).read_text(encoding='utf-8').replace('\r\n', '\n')


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


# ---- 1. Vulkan failure
s = read(work / 'vulkan-prototype' / 'batched' / 'gpu_replay.cpp')
s = sub(s, '#include <vulkan/vulkan_core.h>\n', '''#include <vulkan/vulkan_core.h>
#define WIN32_LEAN_AND_MEAN // claude-robust: MessageBoxA
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <thread>
''')
s = sub(s, '''void submitGpuSprites(std::span<const SpriteDraw> draws)
{''', '''namespace {
// claude-robust: a failed GPU draw ended the program with no word to the player (the window vanished).
// Now a "[fatal]" line on stderr and a message box first; the exit code stays 72. Only the first thread
// that fails reports; any other one waits for its exit. PS2X_ROBUST_OLD=1 = as before,
// PS2X_ERROR_BOX=0 = the line without the box.
bool robustEnvIs(const char* name, char value)
{
    const char* e = std::getenv(name);
    return e && e[0] == value;
}
[[noreturn]] void gpuFatalExit(const char* what)
{
    if (robustEnvIs("PS2X_ROBUST_OLD", '1'))
        std::quick_exit(72);
    static std::atomic<bool> reported{false};
    if (reported.exchange(true))
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    const char* log = std::getenv("SHC_RUN_LOG");
    const char* where = log && *log ? log : "the program's standard error output";
    std::fprintf(stderr, "[fatal] the graphics device failed (%s); the program ends (exit code 72). Log: %s\\n", what, where);
    std::fflush(stderr);
    if (!robustEnvIs("PS2X_ERROR_BOX", '0')) {
        char text[1024];
        std::snprintf(text, sizeof(text),
                      "The graphics device (Vulkan) failed and the game has to close.\\n\\nError: %s\\n\\nDetails are in the log:\\n%s",
                      what, where);
        MessageBoxA(nullptr, text, "Shadow Hearts Covenant - graphics error",
                    MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    }
    std::quick_exit(72);
}
}

void submitGpuSprites(std::span<const SpriteDraw> draws)
{''')
s = sub(s, '''        std::fprintf(stderr, "[gs:vulkan] draw failed: %s\\n", error.what());
        std::fflush(stderr);
        std::quick_exit(72);
''', '''        std::fprintf(stderr, "[gs:vulkan] draw failed: %s\\n", error.what());
        std::fflush(stderr);
        gpuFatalExit(error.what()); // claude-robust
''')
(here / 'gpu_replay.cpp').write_text(s, encoding='utf-8')

# ---- 2. exception on the game thread
s = read(work / 'claude-safety' / 'ps2_runtime_fusion.cpp')
s = sub(s, '#include <sstream>\n', '''#include <sstream>

// claude-robust: an exception on the game thread closed the window without a word to the player.
// Now a "[fatal]" line on stderr and a message box (not when the window was being closed anyway), then as
// before. PS2X_ROBUST_OLD=1 = as before, PS2X_ERROR_BOX=0 = the line without the box.
// (Declared here: raylib's names clash with <windows.h>.)
extern "C" __declspec(dllimport) int __stdcall MessageBoxA(void *, const char *, const char *, unsigned int);
namespace
{
    void robustGameThreadFailed(const char *what, bool stopping)
    {
        const char *old = std::getenv("PS2X_ROBUST_OLD");
        if (old && old[0] == '1')
            return;
        const char *log = std::getenv("SHC_RUN_LOG");
        const char *where = log && *log ? log : "the program's standard error output";
        std::fprintf(stderr, "[fatal] the game stopped on an error (%s); the window closes. Log: %s\\n", what, where);
        std::fflush(stderr);
        const char *box = std::getenv("PS2X_ERROR_BOX");
        if (stopping || (box && box[0] == '0'))
            return;
        char text[1024];
        std::snprintf(text, sizeof(text),
                      "The game stopped because of an internal error and has to close.\\n\\nError: %s\\n\\nDetails are in the log:\\n%s",
                      what, where);
        MessageBoxA(nullptr, text, "Shadow Hearts Covenant - error",
                    0x00000000u /*MB_OK*/ | 0x00000010u /*MB_ICONERROR*/ | 0x00040000u /*MB_TOPMOST*/ |
                        0x00010000u /*MB_SETFOREGROUND*/);
    }
}
''')
s = sub(s, '''        catch (const std::exception &e)
        {
            std::cerr << "Error during program execution: " << e.what() << std::endl;
        }
        catch (...)
        {
            std::cerr << "Error during program execution: unknown exception" << std::endl;
        }
        gameThreadFinished.store(true, std::memory_order_release); });''', '''        catch (const std::exception &e)
        {
            std::cerr << "Error during program execution: " << e.what() << std::endl;
            robustGameThreadFailed(e.what(), isStopRequested()); // claude-robust
        }
        catch (...)
        {
            std::cerr << "Error during program execution: unknown exception" << std::endl;
            robustGameThreadFailed("unknown exception", isStopRequested()); // claude-robust
        }
        gameThreadFinished.store(true, std::memory_order_release); });''')
(here / 'ps2_runtime_fusion.cpp').write_text(s, encoding='utf-8')

# ---- 3. pad while minimized
s = read(work / 'claude-stickfix' / 'ps2_pad.cpp')
s = sub(s, '#include "pad_script.h"\n', '''#include "pad_script.h"
#include <atomic> // claude-robust
#include <chrono>
''')
s = sub(s, '''    constexpr uint8_t kPadAnalogMarker = 0x73;
''', '''    // claude-robust: while the window is minimized raylib waits in glfwWaitEvents and reads no input, so
    // the pad as it was at that moment (a held stick or button) stayed down for the game, which keeps
    // running. Neutral pad (no button, sticks centred) while minimized and for 0.25 s after the window
    // comes back, until raylib has read the pad again. PS2X_ROBUST_OLD=1 = as before.
    bool hostInputPaused()
    {
        static const bool old = [] {
            const char *v = std::getenv("PS2X_ROBUST_OLD");
            return v && v[0] == '1';
        }();
        if (old)
            return false;
        static std::atomic<long long> s_neutralUntilMs{0};
        const long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
        if (IsWindowReady() && IsWindowMinimized())
        {
            s_neutralUntilMs.store(nowMs + 250, std::memory_order_relaxed);
            return true;
        }
        return nowMs < s_neutralUntilMs.load(std::memory_order_relaxed);
    }

    constexpr uint8_t kPadAnalogMarker = 0x73;
''')
s = sub(s, '''    if (useGamepad)
    {''', '''    if (hostInputPaused()) // claude-robust: neutral pad
    {
    }
    else if (useGamepad)
    {''')
(here / 'ps2_pad.cpp').write_text(s, encoding='utf-8')

# ---- 4. vsprintf limit
s = read(work / 'claude-safety' / 'LibC.cpp')
s = sub(s, '''        std::string formatVaList8(uint8_t *rdram, PS2Runtime *runtime, const char *format, uint32_t addr)
''', '''        // claude-robust: vsprintf cut every text at 255 characters, a guard of the runtime that is not the
        // size of any buffer. The game calls vsprintf from three places, each with a buffer on its own stack:
        // 0x2830cc and 0x283a5c in the main program (64 bytes: sp+0xa0 / sp+0x90 up to the saved a0) and
        // 0x46c2f4 in the OPENING overlay's text window (512 bytes: sp+0x30 up to the saved a0), where text
        // was cut at 255. Now the limit is the caller's buffer (found by the return address): 64 for the two,
        // 512 for the third, other callers 256 as before. PS2X_ROBUST_OLD=1 = 256 for every caller as before.
        size_t robustVsprintfBytes(uint32_t ra, size_t oldLimit)
        {
            static const bool old = []
            {
                const char *e = std::getenv("PS2X_ROBUST_OLD");
                return e && e[0] == '1';
            }();
            if (old)
                return oldLimit;
            if (ra == 0x2830d4u || ra == 0x283a64u)
                return 64u;
            if (ra == 0x46c2fcu)
                return 512u;
            return oldLimit;
        }

        std::string formatVaList8(uint8_t *rdram, PS2Runtime *runtime, const char *format, uint32_t addr)
''')
s = sub(s, '''            std::string rendered = formatVaList8(rdram, runtime, formatOwned.c_str(), va_list_addr);
            if (rendered.size() >= kSafeVsprintfBytes)
            {
                rendered.resize(kSafeVsprintfBytes - 1);
            }
''', '''            std::string rendered = formatVaList8(rdram, runtime, formatOwned.c_str(), va_list_addr);
            const uint32_t caller = getRegU32(ctx, 31);
            const size_t limit = robustVsprintfBytes(caller, kSafeVsprintfBytes); // claude-robust
            if (rendered.size() >= limit)
            {
                static std::atomic<uint32_t> s_cutLogs{0u};
                if (limit != kSafeVsprintfBytes && s_cutLogs.fetch_add(1u, std::memory_order_relaxed) < 8u)
                {
                    std::cerr << "[vsprintf] text of " << rendered.size() << " characters cut to " << (limit - 1)
                              << " (caller 0x" << std::hex << caller << ", buffer 0x" << str_addr << std::dec
                              << ")" << std::endl;
                }
                rendered.resize(limit - 1);
            }
''')
(here / 'LibC.cpp').write_text(s, encoding='utf-8')
print('patched gpu_replay.cpp, ps2_runtime_fusion.cpp, ps2_pad.cpp, LibC.cpp in', here)
