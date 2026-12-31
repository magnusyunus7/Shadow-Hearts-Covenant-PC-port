// claude-discswap: asks for a disc change. Kept apart from CD.cpp so <windows.h> does not meet
// raylib's names. A watcher thread (started on the first CD or pad call) turns these into a request:
//   * Ctrl+F7 while the game window is in front: switch to the other disc. Only taken while the
//     game is asking for a disc (CD.cpp checks the game's disc state); otherwise ignored, because
//     changing discs under a running game makes it read the wrong sectors (as on a PS2).
//   * PS2X_DISC_SWAP_FILE=<file>: when the file changes and holds "1" or "2", the same request for
//     that disc; "force 1" / "force 2" changes at once (unattended tests).
//   * PS2X_START_DISC=2: start on disc 2 (applied before the game reads anything).
// A request is an int: the disc number, plus 0x100 when it must not wait for the game.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

namespace
{
    constexpr int kForce = 0x100;
    std::atomic<int> g_request{0};   // 0 = none, else disc number (| kForce)
    std::atomic<int> g_current{1};

    bool foregroundIsOurs()
    {
        HWND w = GetForegroundWindow();
        DWORD pid = 0;
        if (w)
            GetWindowThreadProcessId(w, &pid);
        return pid == GetCurrentProcessId();
    }

    void watcher()
    {
        const char *file = std::getenv("PS2X_DISC_SWAP_FILE");
        std::filesystem::file_time_type lastTime{};
        bool haveTime = false;
        if (file && *file)
        {
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(file, ec);
            if (!ec)
            {
                lastTime = t;   // a file left over from before start does not count
                haveTime = true;
            }
        }
        bool wasDown = false;
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const bool down = (GetAsyncKeyState(VK_F7) & 0x8000) != 0 && (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            if (down && !wasDown && foregroundIsOurs())
            {
                const int target = g_current.load() == 1 ? 2 : 1;
                std::fprintf(stderr, "[disc] Ctrl+F7: change to disc %d\n", target);
                g_request.store(target);
            }
            wasDown = down;

            if (file && *file)
            {
                std::error_code ec;
                const auto t = std::filesystem::last_write_time(file, ec);
                if (!ec && (!haveTime || t != lastTime))
                {
                    lastTime = t;
                    haveTime = true;
                    std::ifstream in(file);
                    std::string word;
                    int disc = 0;
                    bool force = false;
                    if (in >> word)
                    {
                        if (word == "force")
                        {
                            force = true;
                            in >> disc;
                        }
                        else
                            disc = std::atoi(word.c_str());
                    }
                    if (disc == 1 || disc == 2)
                    {
                        std::fprintf(stderr, "[disc] %s: change to disc %d%s\n", file, disc, force ? " (forced)" : "");
                        g_request.store(disc | (force ? kForce : 0));
                    }
                }
            }
        }
    }
}

// Returns the request (disc number | 0x100 when forced) or 0, and clears it. Cheap; called from
// the CD and pad stubs on the game thread.
int discSwapTake()
{
    static std::once_flag once;
    std::call_once(once, []
    {
        if (const char *s = std::getenv("PS2X_START_DISC"); s && s[0] == '2')
            g_request.store(2 | kForce);
        std::thread(watcher).detach();
        std::fprintf(stderr, "[disc] disc change: press Ctrl+F7 in the game window when the game asks for the other disc\n");
    });
    return g_request.exchange(0);
}

void discSwapSetCurrent(int disc)
{
    g_current.store(disc);
}
