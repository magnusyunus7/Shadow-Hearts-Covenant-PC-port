# patch_onelookup.py: guest calls look their target up once (claude-onelookup). Writes this folder's
# ps2_runtime_fusion.cpp from claude-steady's (the source of the linked PS2_RUNTIME_FUSION.obj) and
# copies its live_probe.h.
#
# PS2Runtime::dispatchGuestBranch checked every call target with hasFunction() (generated function
# table, then the loaded overlay banks) and then fetched it with lookupFunction(), which records the
# pc in the dispatch history and repeats the same two lookups. Now a call does the lookup once and,
# when it finds the function, records the pc and calls it: what lookupFunction() would have
# returned, with the same history entry. Jumps and the missing-function path are unchanged.
#
# PS2X_DISPATCH_ONE_LOOKUP=0: the old double lookup. =2: check mode: both, and the function pointers
# compared ("[onelookup] check"). Read once at start-up (a function-local static would cost a
# thread-safe-init check per call).
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
steady = here.parent / 'claude-steady'
shutil.copyfile(steady / 'live_probe.h', here / 'live_probe.h')
s = (steady / 'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
assert 'claude-onelookup' not in s


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
    s = s.replace(old, new)


sub('''bool PS2Runtime::hasFunction(uint32_t address) const
{''', '''// claude-onelookup: see patch_onelookup.py.
static int oneLookupModeInit()
{
    const char *v = std::getenv("PS2X_DISPATCH_ONE_LOOKUP");
    const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
    std::fprintf(stderr, "[onelookup] guest calls look their target up %s (PS2X_DISPATCH_ONE_LOOKUP=%d)\\n",
                 m == 0 ? "twice" : (m == 2 ? "both ways, compared" : "once"), m);
    return m;
}
static const int g_oneLookupMode = oneLookupModeInit();
static uint64_t g_oneLookupChecked = 0, g_oneLookupBad = 0;

bool PS2Runtime::hasFunction(uint32_t address) const
{''')

sub('''    if (!hasFunction(targetPc))
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);

        const MissingFunctionPolicy policy = missingFunctionPolicy();''', '''    // claude-onelookup: the same table and overlay lookup as hasFunction(), once.
    RecompiledFunction foundFn = nullptr;
    if (g_oneLookupMode != 0)
    {
        uint32_t slot = 0u;
        if (generatedFunctionTableSlot(targetPc, slot))
            foundFn = g_ps2RecompiledFunctionTable[slot];
        if (foundFn == nullptr)
            foundFn = ps2x_overlay::find(m_memory.getRDRAM(), targetPc);
        if (g_oneLookupMode == 2)
        {
            const bool had = hasFunction(targetPc);
            ++g_oneLookupChecked;
            if (had != (foundFn != nullptr) && ++g_oneLookupBad <= 20u)
                std::fprintf(stderr, "[onelookup] check MISMATCH target=%08x hasFunction=%d found=%d\\n", targetPc,
                             had ? 1 : 0, foundFn ? 1 : 0);
            if ((g_oneLookupChecked & ((1ull << 24) - 1u)) == 0u)
                std::fprintf(stderr, "[onelookup] check %llu calls, %llu mismatches\\n",
                             static_cast<unsigned long long>(g_oneLookupChecked),
                             static_cast<unsigned long long>(g_oneLookupBad));
        }
    }
    if (g_oneLookupMode != 0 ? foundFn == nullptr : !hasFunction(targetPc))
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);

        const MissingFunctionPolicy policy = missingFunctionPolicy();''')

sub('''    RecompiledFunction targetFn = lookupFunction(targetPc);
    const uint32_t entryPc = ctx->pc;''', '''    RecompiledFunction targetFn;
    if (g_oneLookupMode == 1)
    {
        pushDispatchPc(targetPc); // as lookupFunction() does first
        targetFn = foundFn;
    }
    else
    {
        targetFn = lookupFunction(targetPc);
        if (g_oneLookupMode == 2 && targetFn != foundFn && ++g_oneLookupBad <= 20u)
            std::fprintf(stderr, "[onelookup] check MISMATCH target=%08x: lookupFunction gave another function\\n", targetPc);
    }
    const uint32_t entryPc = ctx->pc;''')

(here / 'ps2_runtime_fusion.cpp').write_text(s, encoding='utf-8')
print('wrote', here / 'ps2_runtime_fusion.cpp')
