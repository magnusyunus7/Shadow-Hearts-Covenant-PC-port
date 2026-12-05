# patch_spellstall.py: writes ps2_runtime_fusion.cpp = claude-fusion558's copy with the attack-stall
# recovery also accepting attack flags 0x61 (actor+0x3C0; the recovery wanted exactly 0x60).
# Seen in game 2026-12-05: an enemy's petrify spell (command 0x1A8) stuck at 2 of 3 hits, model
# back to 'idla', nothing attached, flags 0x61. PS2X_SHC_ATTACK_RECOVERY_SPELL=0 = only 0x60.
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-fusion558' / 'ps2_runtime_fusion.cpp').read_text()

old = "ram[actor + 0x3c0] != 0x60u ||"
assert s.count(old) == 1
s = s.replace(old, "!attackFlagsMatch(ram[actor + 0x3c0]) ||")

anchor = '''    void recoverFusionAttack(uint8_t *ram, uint32_t battle, uint32_t index)
    {'''
helper = '''    // claude-spellstall: bit 0 of actor+0x3C0 is set on spells (seen 0x61 on a petrify spell).
    bool attackFlagsMatch(uint8_t flags)
    {
        static const bool spells = []
        {
            const char *v = std::getenv("PS2X_SHC_ATTACK_RECOVERY_SPELL");
            return !(v && v[0] == '0');
        }();
        return flags == 0x60u || (spells && flags == 0x61u);
    }

'''
assert s.count(anchor) == 1
s = s.replace(anchor, helper + anchor)
(here / 'ps2_runtime_fusion.cpp').write_text(s)
print('wrote', here / 'ps2_runtime_fusion.cpp')
