# claude-cdseek: copies claude-discswap/src (the IOP sources the current build uses) to ./src and
# patches src/emulator/iop_emulator.cpp so a cdvdman completion callback (sceCdRead / sceCdSeek
# done) cannot run before the IOP thread that issued the command has gone on a little.
#
# Why: the game's file module FIO.IRX issues sceCdSeek and only afterwards stores "waiting for the
# seek" (substate 47); the seek-done callback stores "seek done" (2). The port completed the command
# at once and ran the callback 128 IOP cycles later. When a slice end, a timer or another handler
# fell between the import and FIO's store, the callback ran first and FIO overwrote its result:
# FIO waited forever, the EE file loader stayed busy and battles showed no characters.
# On a real PS2 a seek takes milliseconds, so the callback always comes after that store.
#
# Fix: the callback is held until the issuing thread has run kCdvdIssuerInstructions (256) more
# instructions, or kCdvdFallbackCycles (~27 ms of IOP time) have passed (for a thread that blocks
# waiting for it). PS2X_IOP_CD_GATE=0 gives the old behaviour.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
src_from = here.parent / 'claude-discswap' / 'src'
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(src_from, src)

path = src / 'emulator' / 'iop_emulator.cpp'
text = path.read_text(encoding='utf-8')


def sub(old, new, count=1):
    global text
    assert text.count(old) == count, (old, text.count(old))
    text = text.replace(old, new)


sub('        constexpr uint64_t kCdvdCompletionCycles = 128u;\n',
    '        constexpr uint64_t kCdvdCompletionCycles = 128u;\n'
    '        // claude-cdseek: see servicePendingGuestCallbacks.\n'
    '        constexpr uint64_t kCdvdIssuerInstructions = 256u;\n'
    '        constexpr uint64_t kCdvdFallbackCycles = 1000000u;\n'
    '        bool cdGateEnabled()\n'
    '        {\n'
    '            static const bool on = []\n'
    '            {\n'
    '                const char *v = std::getenv("PS2X_IOP_CD_GATE");\n'
    '                return !(v && v[0] == \'0\');\n'
    '            }();\n'
    '            return on;\n'
    '        }\n')

sub('            bool alarm = false;\n        };\n',
    '            bool alarm = false;\n'
    '            // claude-cdseek: cdvdman completion held until thread issuerThread has run up to\n'
    '            // issuerMark instructions (or totalCycles reaches fallbackAt). issuerThread 0 = no hold.\n'
    '            int issuerThread = 0;\n'
    '            uint64_t issuerMark = 0;\n'
    '            uint64_t fallbackAt = 0;\n'
    '        };\n')

sub('''                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    pendingGuestCallbacks.emplace(
                        totalCycles + kCdvdCompletionCycles,
                        ScheduledGuestCallback{
                            callback->address,
                            callback->gp,
                            callback->reason,
                        });
                }''',
    '''                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    ScheduledGuestCallback done{
                        callback->address,
                        callback->gp,
                        callback->reason,
                    };
                    if (cdGateEnabled() && sliceThreadId != 0 && &cpu == sliceCpu && callDepth == 0u)
                    {
                        done.issuerThread = sliceThreadId;
                        done.issuerMark = threadInstructions(sliceThreadId) + kCdvdIssuerInstructions;
                        done.fallbackAt = totalCycles + kCdvdFallbackCycles;
                    }
                    pendingGuestCallbacks.emplace(totalCycles + kCdvdCompletionCycles, done);
                }''')

sub('''            std::vector<ScheduledGuestCallback> callbacks;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                callbacks.push_back(it->second);
                it = pendingGuestCallbacks.erase(it);
            }
            if (callbacks.empty())
                return;
''',
    '''            std::vector<ScheduledGuestCallback> callbacks;
            std::vector<ScheduledGuestCallback> held;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                const ScheduledGuestCallback &c = it->second;
                // claude-cdseek: the thread that issued the CD command has not got on yet. Put the
                // callback back a little later (keeps the fast paths' next-event times valid).
                if (c.issuerThread != 0 && totalCycles < c.fallbackAt &&
                    threadInstructions(c.issuerThread) < c.issuerMark)
                    held.push_back(c);
                else
                    callbacks.push_back(c);
                it = pendingGuestCallbacks.erase(it);
            }
            for (const ScheduledGuestCallback &c : held)
            {
                if (++cdHeldCount <= 5)
                    std::fprintf(stderr, "[iop-cd] completion callback fn=0x%x held: issuing thread %d has not run on yet (%llu held so far)\\n",
                                 c.function, c.issuerThread, static_cast<unsigned long long>(cdHeldCount));
                pendingGuestCallbacks.emplace(totalCycles + 64u, c);
            }
            if (callbacks.empty())
                return;
''')

sub('''                    const uint64_t before = totalCycles;
                    runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                    kernel.endTimeslice(*next, kThreadReturnSentinel);''',
    '''                    const uint64_t before = totalCycles;
                    // claude-cdseek: per-thread instruction counts (threadInstructions()).
                    sliceThreadId = next->id;
                    sliceCpu = &next->cpu;
                    sliceStartInstructions = totalInstructions;
                    runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                    threadInstructionCounts[next->id] += totalInstructions - sliceStartInstructions;
                    sliceThreadId = 0;
                    sliceCpu = nullptr;
                    kernel.endTimeslice(*next, kThreadReturnSentinel);''')

sub('''        bool servicingGuestCallbacks = false;
        uint32_t callDepth = 0u;
''',
    '''        bool servicingGuestCallbacks = false;
        uint32_t callDepth = 0u;
        // claude-cdseek
        int sliceThreadId = 0;
        const CpuState *sliceCpu = nullptr;
        uint64_t sliceStartInstructions = 0;
        std::map<int, uint64_t> threadInstructionCounts;
        uint64_t cdHeldCount = 0;
        uint64_t threadInstructions(int id) const
        {
            const auto it = threadInstructionCounts.find(id);
            uint64_t n = it == threadInstructionCounts.end() ? 0u : it->second;
            if (id == sliceThreadId)
                n += totalInstructions - sliceStartInstructions;
            return n;
        }
''')

path.write_text(text, encoding='utf-8')
print('patched', path)
