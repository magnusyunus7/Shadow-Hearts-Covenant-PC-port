// claude-nolog: forced in after the precompiled header when compiling the recompiled game code.
// PS_LOG_ENTRY (ps2_log.h with AGRESSIVE_LOGS=1) called ps2_log::log_entry on entry and log_exit on
// exit of every recompiled function. Both check fn_trace_enabled() (a function-local static behind
// a thread-safe init guard, not inlined) for PS2X_FNTRACE=1 tracing; that cost ~4.5% of the game
// thread in a battle profile. Here entry only calls the diagnostic hook if one is installed (the
// trace tools still work); PS2X_FNTRACE per-call tracing is not compiled in.
#pragma once
#include "ps2_log.h"
#undef PS_LOG_ENTRY
#define PS_LOG_ENTRY(name)                                       \
    do                                                           \
    {                                                            \
        if (ps2_log::g_ps2xFnEntryHook != nullptr)               \
            ps2_log::g_ps2xFnEntryHook(name);                    \
    } while (0)
