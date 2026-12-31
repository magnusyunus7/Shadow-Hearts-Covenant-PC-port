// claude-gamefast: PS2Runtime::isSpecialAddress() runs before most guest memory accesses and always went through every
// address range. All the special ranges lie at or above 0x10000000, and nearly every address is below it.
// It is an inline function the game code calls out of line, so the linker keeps the copy of the first object that has
// it: this one has to be linked first.
#include "runtime/ps2_address.h"
static __forceinline constexpr bool gamefastSpecial(uint32_t a) { return a >= 0x10000000u && Ps2IsSpecialAddress(a); }
static_assert(PS2_IO_BASE >= 0x10000000u && PS2_GS_PRIV_REG_BASE >= 0x10000000u && PS2_VU0_DATA_BASE >= 0x10000000u && PS2_SCRATCHPAD_BASE >= 0x10000000u);
#define Ps2IsSpecialAddress gamefastSpecial
#include "ps2_runtime.h"
extern "C" bool (*const volatile g_gamefastSpecial)(uint32_t) = &PS2Runtime::isSpecialAddress;
