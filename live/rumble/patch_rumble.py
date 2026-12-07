# Makes this folder's Pad.cpp from the runtime's Kernel/Stubs/Pad.cpp: scePadSetActAlign and
# scePadSetActDirect were empty stubs, so the game's vibration never reached the controller.
# SetActAlign stores the 6-byte actuator map (byte i of the direct data drives actuator align[i]:
# 0 = small motor, on/off; 1 = large motor, 0..255; 0xFF = unused). SetActDirect maps the game's
# bytes through it and hands the motor values to rumble_xinput.cpp. scePadRead marks the pad alive
# for the watcher that stops the motors when the game stops reading the pad. Port 0 only.
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/Stubs/Pad.cpp').read_text()


def sub(old, new):
    global src
    assert src.count(old) == 1, old[:60]
    src = src.replace(old, new)


sub('#include "Pad.h"\n', '''#include "Pad.h"

// claude-rumble (rumble_xinput.cpp)
void rumbleSet(uint32_t small, uint32_t large);
void rumblePadAlive();
''')

sub('''        int g_padReadLogCount = 0;
''', '''        int g_padReadLogCount = 0;
        // claude-rumble: actuator map per port (scePadSetActAlign); default small, large.
        uint8_t g_actAlign[kPadPortCount][6] = {{0u, 1u, 0xFFu, 0xFFu, 0xFFu, 0xFFu},
                                                {0u, 1u, 0xFFu, 0xFFu, 0xFFu, 0xFFu}};
''')

sub('''        ps2TraceGuestRangeWrite(rdram, dataAddr, 32u, "scePadRead", ctx);
        if (!readPadPortData(port, slot, runtime, data, dataAddr))''',
    '''        ps2TraceGuestRangeWrite(rdram, dataAddr, 32u, "scePadRead", ctx);
        if (port == 0)
            rumblePadAlive();
        if (!readPadPortData(port, slot, runtime, data, dataAddr))''')

sub('''    void scePadSetActAlign(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        setReturnS32(ctx, 1);
    }

    void scePadSetActDirect(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        setReturnS32(ctx, 1);
    }''', '''    void scePadSetActAlign(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint32_t port = getRegU32(ctx, 4);
        const uint8_t *data = getMemPtr(rdram, getRegU32(ctx, 6));
        if (data && port < kPadPortCount)
        {
            std::lock_guard<std::mutex> lock(g_padStateMutex);
            std::memcpy(g_actAlign[port], data, 6);
        }
        setReturnS32(ctx, 1);
    }

    void scePadSetActDirect(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const uint32_t port = getRegU32(ctx, 4);
        const uint8_t *data = getMemPtr(rdram, getRegU32(ctx, 6));
        if (data && port == 0u)
        {
            uint32_t small = 0, large = 0;
            {
                std::lock_guard<std::mutex> lock(g_padStateMutex);
                for (int i = 0; i < 6; ++i)
                {
                    if (g_actAlign[0][i] == 0u)
                        small = data[i] != 0u ? 1u : 0u;
                    else if (g_actAlign[0][i] == 1u)
                        large = data[i];
                }
            }
            rumbleSet(small, large);
        }
        setReturnS32(ctx, 1);
    }''')

(here / 'Pad.cpp').write_text(src)
print('wrote', here / 'Pad.cpp')
