# patch_fusion558.py: writes ps2_runtime_fusion.cpp = claude-gsfront's copy with the attack-stall
# recovery (recoverFusionAttack) also accepting an attacker whose effect list (actor+0x558, items
# linked through +0x3C, type at +0x4C, owner at +0x48) holds only its own type-20 items.
# Seen in game 2026-12-05 (Fusion, command 0x5C): 3 of 4 hits, model back to 'idla', and one
# type-20 item (state 1, owner = attacker) still on the list; it waits for the same lost last-hit
# event, so the old "list must be empty" check kept the recovery from ever firing.
# PS2X_SHC_ATTACK_RECOVERY_LIST=0 = the old check (list must be empty).
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-gsfront' / 'ps2_runtime_fusion.cpp').read_text()

old = '''            read<uint32_t>(ram, actor + 0x500) || read<uint32_t>(ram, actor + 0x558) ||
            read<uint32_t>(ram, actor + 0x560))'''
new = '''            read<uint32_t>(ram, actor + 0x500) || !onlyOwnAttackEffects(ram, actor, index) ||
            read<uint32_t>(ram, actor + 0x560))'''
assert s.count(old) == 1
s = s.replace(old, new)

anchor = '''    void recoverFusionAttack(uint8_t *ram, uint32_t battle, uint32_t index)
    {'''
helper = '''    // claude-fusion558: actor+0x558 is the head of the actor's effect list. Empty, or only type-20
    // items owned by this actor (the attack's own effect, stalled by the same lost event), counts
    // as finished. PS2X_SHC_ATTACK_RECOVERY_LIST=0 = only an empty list.
    bool onlyOwnAttackEffects(const uint8_t *ram, uint32_t actor, uint32_t index)
    {
        using shc_battle_assist::read;
        static const bool relaxed = []
        {
            const char *v = std::getenv("PS2X_SHC_ATTACK_RECOVERY_LIST");
            return !(v && v[0] == '0');
        }();
        uint32_t item = read<uint32_t>(ram, actor + 0x558);
        if (item == 0u)
            return true;
        if (!relaxed)
            return false;
        for (unsigned n = 0; item != 0u; ++n)
        {
            if (n >= 8u || item < 0x100000u || item > PS2_RAM_SIZE - 0x60u)
                return false;
            if (read<uint32_t>(ram, item + 0x4c) != 20u || read<uint32_t>(ram, item + 0x48) != index)
                return false;
            item = read<uint32_t>(ram, item + 0x3c);
        }
        return true;
    }

'''
assert s.count(anchor) == 1
s = s.replace(anchor, helper + anchor)

old2 = '''        std::fprintf(stderr, "[fusion-recovery] frame=%u actor=%u command=%u animationTick=%u/%u<NL>",
                     g_ps2xFrameNo, index, command, progress, duration);'''
old2 = old2.replace('<NL>', chr(92) + 'n')
assert s.count(old2) == 1, 'log line'
s = s.replace(old2, '''        std::fprintf(stderr, "[fusion-recovery] frame=%u actor=%u command=%u animationTick=%u/%u effects=%08x<NL>",
                     g_ps2xFrameNo, index, command, progress, duration, read<uint32_t>(ram, actor + 0x558));''')
s = s.replace('<NL>', chr(92) + 'n')  # literal backslash-n gets mangled by shell edits
(here / 'ps2_runtime_fusion.cpp').write_text(s)
print('wrote', here / 'ps2_runtime_fusion.cpp')
