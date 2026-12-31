#pragma once

// printf-style formatting of IOP guest log calls (Kprintf, printf), so module messages show
// their values. MIPS o32 varargs: after the format in a0 come a1..a3, then the stack from
// sp + 16. Supports the common conversions (d i u x X o c s p %), flags, width, precision and
// the l/h/ll length modifiers (all arguments are 32-bit on the IOP).

#include "../core/iop_cpu.h"
#include "../core/iop_memory.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace ps2x::iop::detail
{
    inline std::string formatGuestPrintf(const IopMemory &memory, const IopCpuState &cpu,
                                         uint32_t formatAddress, uint32_t firstArgRegister)
    {
        const std::string format = memory.readString(formatAddress, 1024u);
        uint32_t nextArg = 0u;
        const auto arg = [&]() -> uint32_t
        {
            const uint32_t index = firstArgRegister + nextArg++;
            if (index <= 7u)
                return cpu.gpr[index];
            // Fifth and later arguments: sp + 16 + 4 * (argument index - 4).
            return memory.read32(cpu.gpr[29] + 16u + 4u * (index - 8u));
        };

        std::string out;
        out.reserve(format.size() + 16u);
        for (size_t i = 0; i < format.size(); ++i)
        {
            const char c = format[i];
            if (c != '%')
            {
                out += c;
                continue;
            }
            size_t j = i + 1u;
            std::string spec = "%";
            while (j < format.size() && std::string_view("-+ #0").find(format[j]) != std::string_view::npos)
                spec += format[j++];
            while (j < format.size() && ((format[j] >= '0' && format[j] <= '9') || format[j] == '.'))
                spec += format[j++];
            while (j < format.size() && (format[j] == 'l' || format[j] == 'h'))
                ++j; // 32-bit arguments regardless
            if (j >= format.size())
            {
                out += format.substr(i);
                break;
            }
            const char conv = format[j];
            char buffer[512];
            buffer[0] = '\0';
            switch (conv)
            {
            case 'd':
            case 'i':
                std::snprintf(buffer, sizeof(buffer), (spec + "d").c_str(), static_cast<int32_t>(arg()));
                break;
            case 'u':
            case 'x':
            case 'X':
            case 'o':
                std::snprintf(buffer, sizeof(buffer), (spec + conv).c_str(), static_cast<unsigned>(arg()));
                break;
            case 'p':
                std::snprintf(buffer, sizeof(buffer), "0x%08x", static_cast<unsigned>(arg()));
                break;
            case 'c':
                buffer[0] = static_cast<char>(arg() & 0xFFu);
                buffer[1] = '\0';
                break;
            case 's':
            {
                const std::string text = memory.readString(arg(), 256u);
                std::snprintf(buffer, sizeof(buffer), (spec + "s").c_str(), text.c_str());
                break;
            }
            case '%':
                buffer[0] = '%';
                buffer[1] = '\0';
                break;
            default: // unknown conversion: keep it as written
                out += format.substr(i, j - i + 1u);
                i = j;
                continue;
            }
            out += buffer;
            i = j;
        }
        return out;
    }
}
