#pragma once
// claude-sndtimer: outcome of the last IopEmulator::callFunction (IOP thread only).
#include <cstdint>

namespace ps2x::iop::detail
{
    inline bool g_lastCallReturned = true; // the function reached its return address
    inline bool g_lastCallYielded = false; // it blocked/yielded instead
    inline uint32_t g_lastCallPc = 0u;     // where it was when the call ended
    inline uint32_t g_lastCallInstructions = 0u;
}
