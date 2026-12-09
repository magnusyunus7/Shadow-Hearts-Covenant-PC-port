# patch_iopret.py: lighter IOP function returns and import calls (claude-iopret). Patches this
# folder's src/emulator/iop_emulator.cpp (a copy of claude-smoothaudio's).
#
# 1. fastBatch() stopped at every `jr ra` and left it to step(), because import stubs are `jr ra`
#    followed by `addiu zero, zero, n` and step() asks IopImportRegistry::decode() about them.
#    decode() returns no import at once when the delay-slot word is not 0x2400xxxx, and step() then
#    runs the `jr ra` through executeInstruction() like any plain instruction. So for those returns
#    fastBatch now runs the `jr ra` itself (iopfast::exec handles jr, and the fast path's check mode
#    already compares it with executeInstruction). Possible import stubs still go to step().
# 2. step() decodes import stubs with decodeImport(): the same search as IopImportRegistry::decode()
#    (back from the stub to the nearest import table header, then forward over the stubs), but on the
#    raw RAM words instead of a read32() call per word.
# 3. iequals() (library names in dispatchImportInner) lowers A-Z itself instead of calling the CRT's
#    std::tolower per character. Same answers: the program never changes the "C" locale, in which
#    std::tolower maps only A-Z.
#
# PS2X_IOP_FAST_RET=0: all three off (old behaviour).
# PS2X_IOP_FAST_RET=2: check mode: every return taken in the fast path is also given to decode()
#                      (must be no import), every decodeImport() result is compared with decode(),
#                      and every iequals() answer with the std::tolower one. Mismatches are logged.
import sys
from pathlib import Path

f = Path(__file__).resolve().parent / 'src' / 'emulator' / 'iop_emulator.cpp'
s = f.read_text(encoding='utf-8')
assert 'claude-iopret' not in s


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
    s = s.replace(old, new)


sub('''        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            if (lhs.size() != rhs.size())
                return false;
            for (size_t i = 0; i < lhs.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
                    std::tolower(static_cast<unsigned char>(rhs[i])))
                    return false;
            }
            return true;
        }
''', '''        // claude-iopret: 0 = old, 1 = on, 2 = on + check (PS2X_IOP_FAST_RET, see patch_iopret.py).
        int retMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_FAST_RET");
                const int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '0' ? 0 : 1));
                std::fprintf(stderr, "[iop-ret] returns in the fast path, inline import decode, ASCII name compare: %s (PS2X_IOP_FAST_RET=%d)\\n",
                             m == 0 ? "off" : (m == 2 ? "on, checked" : "on"), m);
                return m;
            }();
            return mode;
        }
        uint64_t g_retNameChecks = 0, g_retNameBad = 0;

        bool iequalsOld(std::string_view lhs, std::string_view rhs)
        {
            if (lhs.size() != rhs.size())
                return false;
            for (size_t i = 0; i < lhs.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
                    std::tolower(static_cast<unsigned char>(rhs[i])))
                    return false;
            }
            return true;
        }

        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            const int mode = retMode();
            if (mode == 0)
                return iequalsOld(lhs, rhs);
            bool same = lhs.size() == rhs.size();
            for (size_t i = 0; same && i < lhs.size(); ++i)
            {
                const unsigned char a = static_cast<unsigned char>(lhs[i]), b = static_cast<unsigned char>(rhs[i]);
                same = (a >= 'A' && a <= 'Z' ? a + 32u : a) == (b >= 'A' && b <= 'Z' ? b + 32u : b);
            }
            if (mode == 2)
            {
                ++g_retNameChecks;
                if (same != iequalsOld(lhs, rhs) && ++g_retNameBad <= 20u)
                    std::fprintf(stderr, "[iop-ret] NAME MISMATCH %.*s vs %.*s\\n", static_cast<int>(lhs.size()), lhs.data(),
                                 static_cast<int>(rhs.size()), rhs.data());
            }
            return same;
        }
''')

sub('''        inline const bool g_on = ps2x::iop::detail::IopMemory::trimEnabled() && envFlag("PS2X_IOP_FAST", true);
''', '''        inline const bool g_on = ps2x::iop::detail::IopMemory::trimEnabled() && envFlag("PS2X_IOP_FAST", true);
        inline const int g_ret = ps2x::iop::detail::retMode(); // claude-iopret
        inline uint64_t g_retFast = 0, g_retStep = 0, g_retBad = 0, g_decChecks = 0, g_decBad = 0;
''')

sub('''                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                    break;
''', '''                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    // claude-iopret: a jr ra whose delay slot is not `addiu zero, zero, n` is never an
                    // import stub (IopImportRegistry::decode returns nothing), so step() would just run it.
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (iopfast::g_ret == 0 || (delay & 0xFFFF0000u) == 0x24000000u)
                    {
                        ++iopfast::g_retStep;
                        break;
                    }
                    if (iopfast::g_ret == 2)
                    {
                        ++iopfast::g_retFast;
                        if (imports.decode(pc).has_value() && ++iopfast::g_retBad <= 20u)
                            std::fprintf(stderr, "[iop-ret] MISMATCH pc=%08x is an import stub\\n", pc);
                        if ((iopfast::g_retFast & ((1ull << 22) - 1u)) == 0u)
                            std::fprintf(stderr, "[iop-ret] check: %llu returns in the fast path, %llu left to step(), %llu mismatches\\n",
                                         static_cast<unsigned long long>(iopfast::g_retFast),
                                         static_cast<unsigned long long>(iopfast::g_retStep),
                                         static_cast<unsigned long long>(iopfast::g_retBad));
                    }
                }
''')
sub('''            const bool maybeImport = !IopMemory::trimEnabled() || memory.fetch32(cpu.pc) == 0x03E00008u;
            if (const auto import = maybeImport ? imports.decode(cpu.pc) : std::nullopt)
''', '''            const bool maybeImport = !IopMemory::trimEnabled() || memory.fetch32(cpu.pc) == 0x03E00008u;
            if (const auto import = maybeImport ? decodeImport(cpu.pc) : std::nullopt)
''')

sub('''        bool step(CpuState &cpu)
        {
''', '''        // claude-iopret: IopImportRegistry::decode() on the raw RAM words (same search, same result).
        std::optional<IopImportCall> decodeImport(uint32_t pc)
        {
            const uint32_t physicalPc = pc & 0x1FFFFFFFu;
            if (iopfast::g_ret == 0 || (physicalPc & 3u) != 0u || physicalPc + 8u > kRamSize)
                return imports.decode(pc);
            const uint8_t *const ram = memory.fastRamData();
            const auto word = [ram](uint32_t a)
            {
                uint32_t w;
                std::memcpy(&w, ram + a, 4);
                return w;
            };
            std::optional<IopImportCall> out;
            const uint32_t delay = word(physicalPc + 4u);
            if (word(physicalPc) == 0x03E00008u && (delay & 0xFFFF0000u) == 0x24000000u)
            {
                const uint32_t searchBegin = physicalPc > 0x10000u ? physicalPc - 0x10000u : 0u;
                for (uint32_t candidate = physicalPc; candidate >= searchBegin + 20u; candidate -= 4u)
                {
                    const uint32_t table = candidate - 20u;
                    if (word(table) != 0x41E00000u)
                    {
                        if (candidate == searchBegin + 20u)
                            break;
                        continue;
                    }
                    const uint32_t stubs = table + 20u;
                    if (physicalPc < stubs || ((physicalPc - stubs) & 7u) != 0u)
                        continue;
                    bool valid = false;
                    for (uint32_t stub = stubs; stub + 7u < kRamSize && stub <= physicalPc; stub += 8u)
                    {
                        if (word(stub) == 0u && word(stub + 4u) == 0u)
                            break;
                        if (stub == physicalPc)
                        {
                            valid = true;
                            break;
                        }
                    }
                    if (valid)
                    {
                        size_t length = 0u;
                        while (length < 8u && ram[table + 12u + length] != 0u)
                            ++length;
                        uint16_t version;
                        std::memcpy(&version, ram + table + 8u, 2);
                        out = IopImportCall{std::string(reinterpret_cast<const char *>(ram + table + 12u), length),
                                            static_cast<uint16_t>(delay & 0xFFFFu), version};
                        break;
                    }
                }
            }
            if (iopfast::g_ret == 2)
            {
                const auto ref = imports.decode(pc);
                ++iopfast::g_decChecks;
                const bool same = ref.has_value() == out.has_value() &&
                                  (!ref || (ref->library == out->library && ref->ordinal == out->ordinal &&
                                            ref->version == out->version));
                if (!same && ++iopfast::g_decBad <= 20u)
                    std::fprintf(stderr, "[iop-ret] DECODE MISMATCH pc=%08x\\n", pc);
                if ((iopfast::g_decChecks & ((1ull << 20) - 1u)) == 0u)
                    std::fprintf(stderr, "[iop-ret] check: %llu import decodes, %llu mismatches; %llu name compares, %llu mismatches\\n",
                                 static_cast<unsigned long long>(iopfast::g_decChecks),
                                 static_cast<unsigned long long>(iopfast::g_decBad),
                                 static_cast<unsigned long long>(g_retNameChecks),
                                 static_cast<unsigned long long>(g_retNameBad));
            }
            return out;
        }

        bool step(CpuState &cpu)
        {
''')
f.write_text(s, encoding='utf-8')
print('patched', f)
