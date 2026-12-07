// rumble_test.exe: checks controller vibration without the game, with the same code the game build
// uses (rumble_pad.cpp). Plug the pad in, run it: both motors for 1 s, then the strong motor alone,
// then the weak motor alone, then off. The console says which pad it found.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

void rumblePadAlive();
void rumbleSet(uint32_t small, uint32_t large);

static void hold(uint32_t small, uint32_t large, int ms, const char *what)
{
    std::printf("%s\n", what);
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end)
    {
        rumblePadAlive();
        rumbleSet(small, large);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

int main()
{
    std::printf("Controller vibration test (looks for an XInput pad, else a DualShock 4 / DualSense on USB)\n");
    hold(1, 255, 2500, "both motors (the first second may be spent finding the pad)...");
    hold(0, 0, 500, "off");
    hold(0, 255, 1000, "strong motor...");
    hold(0, 0, 500, "off");
    hold(1, 0, 1000, "weak motor...");
    hold(0, 0, 500, "off");
    std::printf("done. If nothing vibrated, see the [pad-rumble] lines above.\n");
    return 0;
}
