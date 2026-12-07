// claude-dsrumble: controller vibration for XInput pads and, without any driver or Steam Input, for
// Sony pads through their own HID output report (DualShock 4: USB report 0x05 / Bluetooth 0x11;
// DualSense: USB 0x02 / Bluetooth 0x31; layouts as in SDL's HIDAPI drivers). Replaces
// claude-rumble's rumble_xinput.cpp with the same two entry points.
// The pad stubs call rumbleSet() with the DualShock 2 motor values (small motor on/off, large motor
// 0..255) and rumblePadAlive() on every pad read. A sender thread writes to the pad, so a slow HID
// write never holds the game thread; it also turns the motors off while the game is not reading the
// pad (frozen, exiting) and back on when reads resume.
// PS2X_PAD_RUMBLE=0 disables it; PS2X_PAD_RUMBLE_SCALE=<percent> scales strength;
// PS2X_PAD_RUMBLE_HID=0 leaves Sony pads alone (XInput only). Sony pads on Bluetooth only with
// PS2X_PAD_RUMBLE_BT=1: the vibration report switches them to their extended input reports, which
// the standard Windows controller driver (DirectInput, what the port reads) does not understand, so
// the buttons would stop working until the pad reconnects.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xinput.h>
#include <setupapi.h>
#include <hidsdi.h>
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using GetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
    using SetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_VIBRATION *);

    std::mutex g_mutex;
    std::condition_variable g_wake;
    uint32_t g_wantSmall = 0;   // what the game asked for
    uint32_t g_wantLarge = 0;
    bool g_dirty = false;
    std::atomic<int64_t> g_lastRead{0};
    uint32_t g_scale = 100;
    bool g_hidOn = true;
    bool g_btOn = false;
    uint32_t g_logged = 0;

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
            const char *h = std::getenv("PS2X_PAD_RUMBLE_HID");
            g_hidOn = !(h && h[0] == '0');
            const char *bt = std::getenv("PS2X_PAD_RUMBLE_BT");
            g_btOn = bt && bt[0] == '1';
            std::fprintf(stderr, "[pad-rumble] %s (strength %u%%, Sony pads %s)\n",
                         result ? "on" : "off (PS2X_PAD_RUMBLE=0)", g_scale, g_hidOn ? "direct" : "off");
            return result;
        }();
        return on;
    }

    // ---- XInput ------------------------------------------------------------------------------
    struct XInputPad
    {
        GetStateFn getState = nullptr;
        SetStateFn setState = nullptr;
        int user = -1;

        bool load()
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
                    getState = reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState"));
                    setState = reinterpret_cast<SetStateFn>(GetProcAddress(m, "XInputSetState"));
                }
            }
            return getState && setState;
        }

        bool find()
        {
            if (user >= 0)
                return true;
            if (!load())
                return false;
            for (DWORD i = 0; i < 4; ++i)
            {
                XINPUT_STATE st{};
                if (getState(i, &st) == ERROR_SUCCESS)
                {
                    user = static_cast<int>(i);
                    std::fprintf(stderr, "[pad-rumble] vibrating XInput pad %d\n", user);
                    return true;
                }
            }
            return false;
        }

        bool send(uint32_t large, uint32_t small)
        {
            XINPUT_VIBRATION v{static_cast<WORD>(large * 257u), static_cast<WORD>(small * 257u)};
            if (setState(static_cast<DWORD>(user), &v) != ERROR_SUCCESS)
            {
                user = -1;
                return false;
            }
            return true;
        }
    };

    // ---- Sony HID ----------------------------------------------------------------------------
    uint32_t crc32Update(uint32_t crc, const uint8_t *p, size_t n)
    {
        for (size_t i = 0; i < n; ++i)
        {
            crc ^= p[i];
            for (int k = 0; k < 8; ++k)
                crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        return crc;
    }

    struct SonyPad
    {
        HANDLE h = INVALID_HANDLE_VALUE;
        bool dualSense = false;
        bool bluetooth = false;
        USHORT outLen = 0;
        std::string name;

        void close()
        {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }

        bool find()
        {
            if (h != INVALID_HANDLE_VALUE)
                return true;
            GUID hidGuid;
            HidD_GetHidGuid(&hidGuid);
            HDEVINFO set = SetupDiGetClassDevsA(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
            if (set == INVALID_HANDLE_VALUE)
                return false;
            SP_DEVICE_INTERFACE_DATA ifd{};
            ifd.cbSize = sizeof(ifd);
            for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hidGuid, i, &ifd); ++i)
            {
                DWORD need = 0;
                SetupDiGetDeviceInterfaceDetailA(set, &ifd, nullptr, 0, &need, nullptr);
                std::vector<uint8_t> buf(need);
                auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A *>(buf.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
                if (!SetupDiGetDeviceInterfaceDetailA(set, &ifd, detail, need, nullptr, nullptr))
                    continue;
                HANDLE dev = CreateFileA(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (dev == INVALID_HANDLE_VALUE)
                    dev = CreateFileA(detail->DevicePath, GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (dev == INVALID_HANDLE_VALUE)
                    continue;
                HIDD_ATTRIBUTES attr{};
                attr.Size = sizeof(attr);
                bool keep = false;
                if (HidD_GetAttributes(dev, &attr) && attr.VendorID == 0x054C)
                {
                    const USHORT pid = attr.ProductID;
                    const bool ds4 = pid == 0x05C4 || pid == 0x09CC || pid == 0x0BA0;
                    const bool ds5 = pid == 0x0CE6 || pid == 0x0DF2;
                    PHIDP_PREPARSED_DATA pre = nullptr;
                    HIDP_CAPS caps{};
                    if ((ds4 || ds5) && HidD_GetPreparsedData(dev, &pre))
                    {
                        if (HidP_GetCaps(pre, &caps) == HIDP_STATUS_SUCCESS && caps.OutputReportByteLength > 0)
                        {
                            keep = true;
                            dualSense = ds5;
                            outLen = caps.OutputReportByteLength;
                            // USB pads report a short output report (DS4 32, DualSense 48); over
                            // Bluetooth the descriptor is the long generic one.
                            bluetooth = ds4 ? outLen != 32 : outLen != 48;
                            name = std::string(ds5 ? "DualSense" : "DualShock 4") + (bluetooth ? " (Bluetooth)" : " (USB)");
                            if (bluetooth && !g_btOn)
                            {
                                keep = false;
                                static bool told = false;
                                if (!told)
                                {
                                    told = true;
                                    std::fprintf(stderr, "[pad-rumble] %s found: no vibration over Bluetooth unless PS2X_PAD_RUMBLE_BT=1 (it can stop the buttons working); use USB\n", name.c_str());
                                }
                            }
                        }
                        HidD_FreePreparsedData(pre);
                    }
                }
                if (keep)
                {
                    h = dev;
                    std::fprintf(stderr, "[pad-rumble] vibrating %s, output report %u bytes\n", name.c_str(), outLen);
                    break;
                }
                CloseHandle(dev);
            }
            SetupDiDestroyDeviceInfoList(set);
            return h != INVALID_HANDLE_VALUE;
        }

        bool write(std::vector<uint8_t> &r)
        {
            if (r.size() < outLen)
                r.resize(outLen, 0);
            DWORD written = 0;
            if (WriteFile(h, r.data(), static_cast<DWORD>(r.size()), &written, nullptr))
                return true;
            if (HidD_SetOutputReport(h, r.data(), static_cast<ULONG>(r.size())))
                return true;
            std::fprintf(stderr, "[pad-rumble] %s write failed (%lu): unplugged?\n", name.c_str(), GetLastError());
            close();
            return false;
        }

        // large = strong (low-frequency, left) motor, small = weak (high-frequency, right) motor.
        bool send(uint32_t large, uint32_t small)
        {
            std::vector<uint8_t> r;
            if (!dualSense && !bluetooth)
            {
                r.assign(32, 0);
                r[0] = 0x05;
                r[1] = 0x01;   // rumble only: the light bar is left as it is
                r[4] = static_cast<uint8_t>(small);
                r[5] = static_cast<uint8_t>(large);
            }
            else if (!dualSense)
            {
                r.assign(78, 0);
                r[0] = 0x11;
                r[1] = 0xC4;   // HID + CRC, 4 ms report interval
                r[3] = 0x01;   // rumble only
                r[6] = static_cast<uint8_t>(small);
                r[7] = static_cast<uint8_t>(large);
            }
            else if (!bluetooth)
            {
                r.assign(48, 0);
                r[0] = 0x02;
                r[1] = 0x03;   // rumble emulation + no audio haptics
                r[3] = static_cast<uint8_t>(small);
                r[4] = static_cast<uint8_t>(large);
            }
            else
            {
                r.assign(78, 0);
                r[0] = 0x31;
                r[1] = 0x02;
                r[2] = 0x03;
                r[4] = static_cast<uint8_t>(small);
                r[5] = static_cast<uint8_t>(large);
            }
            if (bluetooth)
            {
                const uint8_t seed = 0xA2;
                uint32_t crc = crc32Update(0xFFFFFFFFu, &seed, 1);
                crc = ~crc32Update(crc, r.data(), r.size() - 4);
                std::memcpy(r.data() + r.size() - 4, &crc, 4);
                // Bluetooth reports are sent at their own size.
                DWORD written = 0;
                if (WriteFile(h, r.data(), static_cast<DWORD>(r.size()), &written, nullptr) ||
                    HidD_SetOutputReport(h, r.data(), static_cast<ULONG>(r.size())))
                    return true;
                std::fprintf(stderr, "[pad-rumble] %s write failed (%lu): unplugged?\n", name.c_str(), GetLastError());
                close();
                return false;
            }
            return write(r);
        }
    };

    void stopAtExit();

    void sender()
    {
        XInputPad xpad;
        SonyPad spad;
        uint32_t sentLarge = 0, sentSmall = 0;
        bool sentValid = false;
        int64_t nextScan = 0;
        std::atexit(stopAtExit);
        for (;;)
        {
            uint32_t large = 0, small = 0;
            {
                std::unique_lock<std::mutex> lock(g_mutex);
                g_wake.wait_for(lock, std::chrono::milliseconds(100), [] { return g_dirty; });
                g_dirty = false;
                const bool alive = nowMs() - g_lastRead.load(std::memory_order_relaxed) <= 500;
                if (alive)
                {
                    large = g_wantLarge * g_scale / 100u;
                    small = g_wantSmall ? 255u * g_scale / 100u : 0u;
                }
            }
            const bool haveX = xpad.user >= 0;
            const bool haveS = spad.h != INVALID_HANDLE_VALUE;
            if (!haveX && !haveS)
            {
                // Look for a pad at most every 2 s, and only once the game has asked for vibration.
                if (!(large || small) || nowMs() < nextScan)
                    continue;
                nextScan = nowMs() + 2000;
                if (!xpad.find() && g_hidOn)
                    spad.find();
                static bool toldNone = false;
                if (xpad.user < 0 && spad.h == INVALID_HANDLE_VALUE && !toldNone)
                {
                    toldNone = true;
                    std::fprintf(stderr, "[pad-rumble] no XInput pad or USB DualShock 4 / DualSense found (looking again every 2 s)\n");
                }
                sentValid = false;
            }
            if (sentValid && large == sentLarge && small == sentSmall)
                continue;
            bool ok = false;
            if (xpad.user >= 0)
                ok = xpad.send(large, small);
            else if (spad.h != INVALID_HANDLE_VALUE)
                ok = spad.send(large, small);
            if (ok)
            {
                sentLarge = large;
                sentSmall = small;
                sentValid = true;
            }
            else
                sentValid = false;
        }
    }

    void startSender()
    {
        static std::once_flag once;
        std::call_once(once, [] { std::thread(sender).detach(); });
    }

    void stopAtExit()
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_wantLarge = 0;
            g_wantSmall = 0;
            g_dirty = true;
        }
        g_wake.notify_one();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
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
    startSender();
    small = small ? 1u : 0u;
    large &= 0xFFu;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (small == g_wantSmall && large == g_wantLarge)
            return;
        if ((small || large) && g_logged < 8)
        {
            ++g_logged;
            std::fprintf(stderr, "[pad-rumble] game set small=%u large=%u\n", small, large);
        }
        g_wantSmall = small;
        g_wantLarge = large;
        g_dirty = true;
    }
    g_wake.notify_one();
}
