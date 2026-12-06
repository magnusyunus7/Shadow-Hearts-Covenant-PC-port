# Copies claude-tickbudget\src (the IOP sources the current builds use) to src\ and trims work the IOP
# interpreter did for every instruction, all exact (same instructions, same order, same results):
#  - the import-stub lookup (IopImportRegistry::decode, a call into another file plus its own memory
#    read) only runs when the instruction is "jr ra" (0x03E00008), the first thing decode checks;
#  - the DMA start/cancel hand-over (schedulePendingDma: two calls) only runs when one is waiting;
#  - the guest-callback queue (servicePendingGuestCallbacks) is only entered when its first entry is
#    due (it returned without doing anything otherwise);
#  - instruction fetch reads IOP RAM directly instead of calling IopMemory::read32 (same bytes;
#    other addresses still go through read32).
# PS2X_IOP_TRIM=0 = old per-instruction path.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
srcdir = here / 'src'
if srcdir.exists():
    shutil.rmtree(srcdir)
shutil.copytree(here.parent / 'claude-tickbudget' / 'src', srcdir)


def patch(rel, pairs):
    p = srcdir / rel
    s = p.read_text(encoding='utf-8')
    for old, new in pairs:
        assert s.count(old) == 1, (rel, old[:80], s.count(old))
        s = s.replace(old, new)
    p.write_text(s, encoding='utf-8')


# IopMemory: two inline helpers (no new data members, so the layout other objects see is unchanged).
patch('emulator/core/iop_memory.h', [(
    '''        [[nodiscard]] std::span<const uint8_t> ram() const noexcept { return m_ram; }
''', '''        [[nodiscard]] std::span<const uint8_t> ram() const noexcept { return m_ram; }
        // claude-ioptrim: a DMA start or cancel is waiting for takeDmaStart/takeDmaCancel.
        [[nodiscard]] bool hasDmaEvent() const noexcept { return m_dmaStart.has_value() || m_dmaCancel.has_value(); }
        // claude-ioptrim: read32 with its first case (aligned word in RAM) inline.
        [[nodiscard]] uint32_t fetch32(uint32_t address) const
        {
            const uint32_t phys = address & 0x1FFFFFFFu;
            if ((phys & 3u) == 0u && phys + 3u < RamSize && m_ram.size() >= RamSize)
            {
                uint32_t value;
                std::memcpy(&value, m_ram.data() + phys, sizeof(value));
                return value;
            }
            return read32(address);
        }
        [[nodiscard]] static bool trimEnabled() noexcept { return s_trim; }
        static inline const bool s_trim = []
        {
            const char *v = std::getenv("PS2X_IOP_TRIM");
            return !(v && v[0] == '0');
        }();
''')])
s = (srcdir / 'emulator/core/iop_memory.h').read_text(encoding='utf-8')
for inc in ('#include <cstring>', '#include <cstdlib>'):
    if inc not in s:
        s = s.replace('#pragma once\n', '#pragma once\n' + inc + '\n', 1)
        assert inc in s
(srcdir / 'emulator/core/iop_memory.h').write_text(s, encoding='utf-8')

# Interpreter: fetch through the inline path.
patch('emulator/core/iop_cpu.cpp', [(
    '''        const uint32_t instruction = m_memory.read32(pc);''',
    '''        const uint32_t instruction = IopMemory::trimEnabled() ? m_memory.fetch32(pc) : m_memory.read32(pc);''')])

# Emulator step loop.
patch('emulator/iop_emulator.cpp', [
    ('''            if (const auto import = imports.decode(cpu.pc))
            {
                const ImportDisposition disposition = dispatchImport(*import, cpu);''',
     '''            const bool maybeImport = !IopMemory::trimEnabled() || memory.fetch32(cpu.pc) == 0x03E00008u;
            if (const auto import = maybeImport ? imports.decode(cpu.pc) : std::nullopt)
            {
                const ImportDisposition disposition = dispatchImport(*import, cpu);'''),
    ('''            const bool running = cpuCore.executeInstruction(cpu);
            schedulePendingDma();''',
     '''            const bool running = cpuCore.executeInstruction(cpu);
            if (!IopMemory::trimEnabled() || memory.hasDmaEvent())
                schedulePendingDma();'''),
    ('''                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                    servicePendingGuestCallbacks();
            }''',
     '''                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles))
                    servicePendingGuestCallbacks();
            }'''),
])
print('patched', srcdir)
