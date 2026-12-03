from pathlib import Path
import shutil
import subprocess

work = Path(__file__).resolve().parent
game = work.parent / "vulkan-prototype/game"
assist = game / "battle-assist"
source = (assist / "ps2_runtime_battle_assist.cpp").read_text()


def insert(marker, replacement):
    global source
    assert source.count(marker) == 1, marker
    source = source.replace(marker, replacement, 1)


insert("    constexpr uint32_t kGuestHeapDefaultBase",
       (work / "exit_capture.inc").read_text() + "\n    constexpr uint32_t kGuestHeapDefaultBase")
insert("    constexpr uint32_t kGuestHeapDefaultAlignment",
       (work / "replay.inc").read_text() + "\n    constexpr uint32_t kGuestHeapDefaultAlignment")
insert("    constexpr uint32_t kGuestHeapHardLimit",
       (work / "voice_recovery.inc").read_text() + "\n    constexpr uint32_t kGuestHeapHardLimit")
insert("    // Refresh immediately before",
       """    static const bool captureBattleExit = battleExitCapturePath() != nullptr;
    if (captureBattleExit && rdram &&
        (kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall))
        observeBattleExit(rdram, *ctx, sourcePc, targetPc, kind == GuestBranchKind::IndirectCall);

    // Sample from the top-level battle callback before the guest can yield in its audio checks.
    if (sourcePc == 0x409248u && targetPc == 0x45f510u && rdram)
        recoverStalledVictoryAudio(*this, rdram, *ctx, GPR_U32(ctx, 4));

    // Refresh immediately before""")
insert("            m_eeScheduler->run();\n",
       "            m_eeScheduler->run();\n"
       "            saveBattleExit(m_memory, *m_eeScheduler, m_cpuContext);\n")
insert("void PS2Runtime::run()\n{\n",
       """void PS2Runtime::run()
{
    if (const char *path = gargoyleReplayPath())
    {
        replayGargoyle(*this, path);
        return;
    }
""")
insert("    if (m_eeScheduler && m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))",
       """    static const bool replay = gargoyleReplayPath() != nullptr;
    if (replay)
    {
        static unsigned transfers = 0;
        if (++transfers > 50000)
            throw std::runtime_error("Replay exceeded the guest call limit at " +
                                     std::string(debugName ? debugName : "branch") +
                                     " from " + std::to_string(sourcePc));
        if (isCall && sourcePc >= 0x4959f4u && sourcePc <= 0x495f90u)
            std::fprintf(stderr, "[replay:call] %08x>%08x\\n", sourcePc, targetPc);
        // Skip per-frame battle effects, actor drawing and the camera update in
        // RAM-only replay. The capture does not include IOP or GPU device state.
        if (sourcePc == 0x4729a4u || sourcePc == 0x4729ccu || sourcePc == 0x4729d8u)
        {
            ctx->pc = fallthroughPc;
            return true;
        }
    }
    if (!replay && m_eeScheduler && m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))""")
insert("    const bool due = m_eeScheduler->checkpointDue(cycles);",
       """    static const bool replay = gargoyleReplayPath() != nullptr;
    const bool due = !replay && m_eeScheduler->checkpointDue(cycles);""")

cpp = work / "ps2_runtime_gargoyle.cpp"
cpp.write_text(source)
obj = work / "PS2_RUNTIME_GARGOYLE.obj"
compile_flags = (assist / "runtime.rsp").read_text().strip()
compile_flags = compile_flags.replace("/Fobattle-assist/PS2_RUNTIME_BATTLE_ASSIST.obj", f'/Fo"{obj}"')
compile_flags = compile_flags.replace("/Fdbattle-assist/PS2_RUNTIME_BATTLE_ASSIST.pdb", f'/Fd"{work / "gargoyle.pdb"}"')
compile_flags = compile_flags.replace("battle-assist/ps2_runtime_battle_assist.cpp",
                                      f'/I"{assist}" "{cpp}"')
response = work / "compile.rsp"
response.write_text(compile_flags + "\n", encoding="ascii")
subprocess.run(["cl", f"@{response}"], check=True, cwd=game)

link_flags = (work.parent / "shatter/link.rsp").read_text()
old = str(assist / "PS2_RUNTIME_BATTLE_ASSIST.obj")
assert link_flags.count(old) == 1
link_flags = link_flags.replace(old, str(obj))
shutil.copyfile(game / "vu-gs-shatter-test.pgd", game / "vu-gs-victory-fade.pgd")
link_flags = link_flags.replace("vu-gs-shatter-test.pgd", "vu-gs-victory-fade.pgd")
link_flags = link_flags.replace("ps2EntryRunner.vulkan-shatter-test.", "ps2EntryRunner.vulkan-victory-fade.")
response = work / "link.rsp"
response.write_text(link_flags, encoding="ascii")
subprocess.run(["link", f"@{response}"], check=True, cwd=game)
