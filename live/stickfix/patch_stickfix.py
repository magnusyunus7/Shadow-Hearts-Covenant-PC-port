# Makes this folder's ps2_pad.cpp from claude-padscript's (the pad backend the current builds link).
# PC sticks report a round range: pushed fully to a diagonal, each axis reads about 0.71, i.e. bytes
# ~37/218 instead of the ~0/255 a DualShock 2 gives in its corners. The game decides walk/run from the
# axis values, so a full diagonal push only walks. Fix: map the round range onto the square one
# radially (direction kept, the larger axis gets the full push distance), and convert to bytes with
# rounding so a full push reaches 0/255. Straight up/down/left/right are unchanged (except 1 -> 0 at
# full left/up). PS2X_PAD_SQUARE=0 = old conversion.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-padscript' / 'ps2_pad.cpp').read_text()

old_inc = '#include <cstring>\n'
new_inc = '''#include <cstring>
#include <cmath>
#include <cstdlib>
#include <algorithm>
'''
assert src.count(old_inc) == 1
src = src.replace(old_inc, new_inc)

old_ns = '''namespace
{
    constexpr uint8_t kPadAnalogMarker = 0x73;'''
new_ns = '''namespace
{
    // PS2X_PAD_SQUARE=0: old per-axis conversion (round PC stick range, diagonals stop at ~0.71).
    bool padSquareEnabled()
    {
        static const bool on = [] {
            const char *v = std::getenv("PS2X_PAD_SQUARE");
            return !(v && v[0] == '0');
        }();
        return on;
    }

    // Radial circle -> square: keeps the direction, gives the larger axis the full push distance.
    void squareStick(float &x, float &y)
    {
        const float m = std::max(std::fabs(x), std::fabs(y));
        if (m < 1e-4f)
            return;
        const float r = std::min(std::sqrt(x * x + y * y), 1.0f);
        const float k = r / m;
        x = std::clamp(x * k, -1.0f, 1.0f);
        y = std::clamp(y * k, -1.0f, 1.0f);
    }

    uint8_t stickByte(float v)
    {
        return static_cast<uint8_t>(std::lround((std::clamp(v, -1.0f, 1.0f) + 1.0f) * 127.5f));
    }

    constexpr uint8_t kPadAnalogMarker = 0x73;'''
assert src.count(old_ns) == 1
src = src.replace(old_ns, new_ns)

old_axes = '''        data[6] = static_cast<uint8_t>(128 + lx * 127);
        data[7] = static_cast<uint8_t>(128 + ly * 127);
        data[4] = static_cast<uint8_t>(128 + rx * 127);
        data[5] = static_cast<uint8_t>(128 + ry * 127);'''
new_axes = '''        if (padSquareEnabled())
        {
            squareStick(lx, ly);
            squareStick(rx, ry);
            data[6] = stickByte(lx);
            data[7] = stickByte(ly);
            data[4] = stickByte(rx);
            data[5] = stickByte(ry);
        }
        else
        {
            data[6] = static_cast<uint8_t>(128 + lx * 127);
            data[7] = static_cast<uint8_t>(128 + ly * 127);
            data[4] = static_cast<uint8_t>(128 + rx * 127);
            data[5] = static_cast<uint8_t>(128 + ry * 127);
        }'''
assert src.count(old_axes) == 1
src = src.replace(old_axes, new_axes)
(here / 'ps2_pad.cpp').write_text(src)
print('wrote', here / 'ps2_pad.cpp')
