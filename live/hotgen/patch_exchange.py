# patch_exchange.py: ps2_runtime_fusion.cpp of claude-gamefast plus ps2x_overlay::exchange() for hot_swap.cpp.
from pathlib import Path
here = Path(__file__).resolve().parent
t = (here.parent / 'claude-gamefast' / 'ps2_runtime_fusion.cpp').read_bytes().decode('utf-8')
nl = '\r\n' if '\r\n' in t else '\n'
a = '    PS2Runtime::RecompiledFunction find(const uint8_t *rdram, uint32_t address)' + nl
assert t.count(a) == 1
add = '''    // claude-hotgen: one entry of a bank's table, if it still holds `before`. The tables are the generated files' g_table arrays.
    bool exchange(const char *name, uint32_t address, PS2Runtime::RecompiledFunction before, PS2Runtime::RecompiledFunction after)
    {
        for (const Bank &bank : banks())
        {
            if (std::strcmp(bank.name, name) != 0 || address < bank.tableBase || ((address - bank.tableBase) >> 2) >= bank.slotCount)
                continue;
            PS2Runtime::RecompiledFunction &slot = const_cast<PS2Runtime::RecompiledFunction &>(bank.table[(address - bank.tableBase) >> 2]);
            if (slot != before)
                continue;
            slot = after;
            return true;
        }
        return false;
    }

'''
(here / 'ps2_runtime_fusion.cpp').write_bytes(t.replace(a, add.replace('\n', nl) + a).encode('utf-8'))
