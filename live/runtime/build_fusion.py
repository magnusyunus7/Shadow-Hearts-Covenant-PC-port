from pathlib import Path
import shutil
import subprocess

patch = Path(__file__).resolve().parent
work = patch.parent
game = work / 'vulkan-prototype/game'
gargoyle = work / 'gargoyle'
source = (gargoyle / 'ps2_runtime_gargoyle.cpp').read_text()


def insert_once(old, new):
    global source
    assert source.count(old) == 1, old
    source = source.replace(old, new)


insert_once('    const char *gargoyleReplayPath()',
            (patch / 'fusion_recovery.inc').read_text() + '\n' +
            (patch / 'fusion_replay.inc').read_text() + '\n    const char *gargoyleReplayPath()')
insert_once('    // Refresh immediately before',
            '''    if (sourcePc == 0x6b1fecu && targetPc == 0x6c6730u && rdram)
    {
        static const bool baselineReplay = fusionReplayPath() && std::getenv("PS2X_SHC_FUSION_REPLAY_BASELINE");
        if (!baselineReplay)
            recoverFusionAttack(rdram, GPR_U32(ctx, 4), GPR_U32(ctx, 5));
    }

    // Refresh immediately before''')
insert_once('    if (const char *path = gargoyleReplayPath())',
            '''    if (const char *path = fusionReplayPath())
    {
        replayFusion(*this, path);
        return;
    }
    if (const char *path = gargoyleReplayPath())''')
assert source.count('static const bool replay = gargoyleReplayPath() != nullptr;') == 2
source = source.replace('static const bool replay = gargoyleReplayPath() != nullptr;',
                        'static const bool replay = gargoyleReplayPath() || fusionReplayPath();')
insert_once('        if (isCall && sourcePc >= 0x4959f4u',
            '''        if (fusionReplayPath() && isCall && sourcePc >= 0x6c6730u && sourcePc < 0x6cde00u)
            std::fprintf(stderr, "[fusion:call] %08x>%08x\\n", sourcePc, targetPc);
        if (isCall && sourcePc >= 0x4959f4u''')
insert_once('        if (++transfers > 50000)',
            '        if (++transfers > (fusionReplayPath() ? 10000000u : 50000u))')
insert_once('        if (sourcePc == 0x4729a4u || sourcePc == 0x4729ccu || sourcePc == 0x4729d8u)',
            '''        if (!fusionReplayPath() &&
            (sourcePc == 0x4729a4u || sourcePc == 0x4729ccu || sourcePc == 0x4729d8u))''')
insert_once('    const uint64_t suspendsBefore = g_eeSuspendCount;\n    targetFn(rdram, ctx, this);',
            '''    const uint64_t suspendsBefore = g_eeSuspendCount;
    const bool fusionReturn = sourcePc == 0x6cc888u && targetPc == 0x4ea7e0u && rdram;
    const uint32_t battle = fusionReturn ? GPR_U32(ctx, 4) : 0u;
    const uint32_t actorIndex = fusionReturn ? GPR_U32(ctx, 5) : 0u;
    targetFn(rdram, ctx, this);
    if (fusionReturn && ctx->pc == fallthroughPc)
        recoverFusionReturnPosition(rdram, ctx, battle, actorIndex);''')
cpp = patch / 'ps2_runtime_fusion.cpp'
cpp.write_text(source)
obj = patch / 'PS2_RUNTIME_FUSION.obj'
flags = (gargoyle / 'compile.rsp').read_text()
flags = flags.replace(str(gargoyle / 'PS2_RUNTIME_GARGOYLE.obj'), str(obj))
flags = flags.replace(str(gargoyle / 'gargoyle.pdb'), str(patch / 'fusion.pdb'))
flags = flags.replace(str(gargoyle / 'ps2_runtime_gargoyle.cpp'), str(cpp))
response = patch / 'fusion-compile.rsp'
response.write_text(flags, encoding='ascii')
subprocess.run(['cl', f'@{response}'], cwd=game, check=True)

options = (patch / 'link.rsp').read_text()
assert options.count(str(gargoyle / 'PS2_RUNTIME_GARGOYLE.obj')) == 1
options = options.replace(str(gargoyle / 'PS2_RUNTIME_GARGOYLE.obj'), str(obj))
shutil.copyfile(game / 'vu-gs-soul-charge.pgd', game / 'vu-gs-fusion.pgd')
options = options.replace('vu-gs-soul-charge.pgd', 'vu-gs-fusion.pgd')
options = options.replace('ps2EntryRunner.vulkan-soul-charge.', 'ps2EntryRunner.vulkan-fusion.')
response = patch / 'fusion-link.rsp'
response.write_text(options, encoding='ascii')
subprocess.run(['link', f'@{response}'], cwd=game, check=True)
