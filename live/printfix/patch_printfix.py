# patch_printfix.py: LibC.cpp here = the runtime's LibC.cpp with the game's variable argument lists
# read in 8-byte steps. The game (EE ABI) saves every argument with sd, so each takes 8 bytes;
# vsprintf stepped 4, so in "%d/%d" the second number was the upper half of the first: always 0
# (menu HP "293/  0", play time "15:00:35"). PS2X_PRINTF_OLD=1 = 4-byte steps as before.
# usage: patch_printfix.py <path of the runtime's Stubs\LibC.cpp>
from pathlib import Path
import sys

here = Path(__file__).resolve().parent
s = Path(sys.argv[1]).read_text(encoding='utf-8').replace('\r\n', '\n')
head = '''namespace ps2_stubs
{
    namespace
    {
'''
assert s.count(head) == 1
s = s.replace(head, head + '''        // claude-printfix: every argument of a guest va_list takes 8 bytes.
        class VaList8
        {
        public:
            VaList8(uint8_t *rdram, PS2Runtime *runtime, uint32_t addr)
                : m_rdram(rdram), m_runtime(runtime), m_curr(addr)
            {
            }
            uint32_t nextU32() { return static_cast<uint32_t>(nextU64()); }
            uint64_t nextU64()
            {
                uint32_t low = 0, high = 0;
                (void)tryReadWordFromGuest(m_rdram, m_runtime, m_curr, low);
                (void)tryReadWordFromGuest(m_rdram, m_runtime, m_curr + 4u, high);
                m_curr += 8u;
                return low | (static_cast<uint64_t>(high) << 32);
            }

        private:
            uint8_t *m_rdram;
            PS2Runtime *m_runtime;
            uint32_t m_curr;
        };

        std::string formatVaList8(uint8_t *rdram, PS2Runtime *runtime, const char *format, uint32_t addr)
        {
            static const bool old = []
            {
                const char *e = std::getenv("PS2X_PRINTF_OLD");
                return e && e[0] == '1';
            }();
            if (old)
                return formatPs2StringWithVaList(rdram, runtime, format, addr);
            VaList8 args(rdram, runtime, addr);
            return formatPs2StringCore(
                rdram, format,
                [&args]() { return args.nextU32(); },
                [&args]() { return args.nextU64(); },
                [rdram, runtime](uint32_t a) { return readPs2CStringBounded(rdram, runtime, a); });
        }

''')
call = 'formatPs2StringWithVaList(rdram, runtime, formatOwned.c_str(), va_list_addr)'
assert s.count(call) == 2
s = s.replace(call, call.replace('formatPs2StringWithVaList', 'formatVaList8'))
(here / 'LibC.cpp').write_text(s, encoding='utf-8')
