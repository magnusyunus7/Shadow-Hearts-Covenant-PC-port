// claude-rumble: controller vibration through XInput (xinput1_4.dll, else xinput9_1_0.dll), loaded on
// first use. Kept apart from Pad.cpp so <windows.h> does not meet raylib's names.
// The pad stubs call rumbleSet() with the DualShock 2 motor values (small motor on/off, large motor
// 0..255) and rumblePadAlive() on every pad read. A watcher thread turns the motors off while the
// game is not reading the pad (frozen, paused in a debugger, exiting) and turns them back on when
// reads resume. PS2X_PAD_RUMBLE=0 disables it; PS2X_PAD_RUMBLE_SCALE=<percent> scales strength.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xinput.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace
{
    using GetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
    using SetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_VIBRATION *);

    std::mutex g_mutex;
    GetStateFn g_getState = nullptr;
    SetStateFn g_setState = nullptr;
    int g_user = -1;              // XInput user index in use, -1 = none found yet
    uint32_t g_wantSmall = 0;     // what the game asked for
    uint32_t g_wantLarge = 0;
    uint32_t g_sentLeft = 0;      // what the pad currently has
    uint32_t g_sentRight = 0;
    bool g_muted = false;         // watcher: game stopped reading the pad
    std::atomic<int64_t> g_lastRead{0};
    uint32_t g_scale = 100;
    uint32_t g_logged = 0;
    std::chrono::steady_clock::time_point g_nextScan{};

    int64_t nowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    bool enabled()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_PAD_RUMBLE");
            const bool result = !(v && v[0] == '0');
            if (const char *s = std::getenv("PS2X_PAD_RUMBLE_SCALE"))
            {
                const long p = std::strtol(s, nullptr, 10);
                g_scale = p < 0 ? 0u : p > 100 ? 100u : static_cast<uint32_t>(p);
            }
            std::fprintf(stderr, "[pad-rumble] %s (strength %u%%)\n", result ? "on" : "off (PS2X_PAD_RUMBLE=0)", g_scale);
            return result;
        }();
        return on;
    }

    bool loadLocked()
    {
        static bool tried = false;
        if (!tried)
        {
            tried = true;
            HMODULE m = LoadLibraryA("xinput1_4.dll");
            if (!m)
                m = LoadLibraryA("xinput9_1_0.dll");
            if (m)
            {
                g_getState = reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState"));
                g_setState = reinterpret_cast<SetStateFn>(GetProcAddress(m, "XInputSetState"));
            }
            if (!g_getState || !g_setState)
                std::fprintf(stderr, "[pad-rumble] XInput not available: no vibration\n");
        }
        return g_getState && g_setState;
    }

    // Finds the first connected XInput pad (rescans at most every 2 s while none is known).
    bool userLocked()
    {
        if (g_user >= 0)
            return true;
        const auto now = std::chrono::steady_clock::now();
        if (now < g_nextScan)
            return false;
        g_nextScan = now + std::chrono::seconds(2);
        for (DWORD i = 0; i < 4; ++i)
        {
            XINPUT_STATE st{};
            if (g_getState(i, &st) == ERROR_SUCCESS)
            {
                g_user = static_cast<int>(i);
                std::fprintf(stderr, "[pad-rumble] vibrating XInput pad %d\n", g_user);
                return true;
            }
        }
        return false;
    }

    void sendLocked()
    {
        if (!loadLocked() || !userLocked())
            return;
        uint32_t left = 0, right = 0;
        if (!g_muted)
        {
            // XInput left = low-frequency (large) motor, right = high-frequency (small) motor.
            left = g_wantLarge * 257u * g_scale / 100u;
            right = g_wantSmall ? 0xFFFFu * g_scale / 100u : 0u;
        }
        if (left == g_sentLeft && right == g_sentRight)
            return;
        XINPUT_VIBRATION v{static_cast<WORD>(left), static_cast<WORD>(right)};
        if (g_setState(static_cast<DWORD>(g_user), &v) != ERROR_SUCCESS)
        {
            g_user = -1; // unplugged: look again later
            return;
        }
        g_sentLeft = left;
        g_sentRight = right;
    }

    void stopAtExit()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_muted = true;
        sendLocked();
    }

    void startWatcher()
    {
        static std::once_flag once;
        std::call_once(once, []
        {
            std::atexit(stopAtExit);
            std::thread([]
            {
                for (;;)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    const bool stale = nowMs() - g_lastRead.load(std::memory_order_relaxed) > 500;
                    std::lock_guard<std::mutex> lock(g_mutex);
                    if (stale != g_muted)
                    {
                        g_muted = stale;
                        sendLocked();
                    }
                }
            }).detach();
        });
    }
}

void rumblePadAlive()
{
    g_lastRead.store(nowMs(), std::memory_order_relaxed);
}

void rumbleSet(uint32_t small, uint32_t large)
{
    if (!enabled())
        return;
    startWatcher();
    std::lock_guard<std::mutex> lock(g_mutex);
    small = small ? 1u : 0u;
    large &= 0xFFu;
    if (small == g_wantSmall && large == g_wantLarge && g_user >= 0)
        return;
    if ((small || large) && g_logged < 8)
    {
        ++g_logged;
        std::fprintf(stderr, "[pad-rumble] game set small=%u large=%u\n", small, large);
    }
    g_wantSmall = small;
    g_wantLarge = large;
    sendLocked();
}
