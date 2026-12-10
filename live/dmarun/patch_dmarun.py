# patch_dmarun.py: DMA chain sends copy contiguous source bytes in one go (claude-dmarun). Writes this
# folder's PS2_MEMORY.cpp from claude-steady's (the source of the linked PS2_MEMORY.obj).
#
# A chain DMA (VIF1/GIF, CHCR mode 1) builds the bytes it sends by walking the DMA tags and appending,
# per tag, the tag's upper 8 bytes (VIF chains with TTE) and then the tag's payload, each with its own
# vector insert (a library memmove call). With ~4100 tags per field frame, most of that time was the
# calls on small pieces. The payload of a CNT/NEXT/CALL/RET/END tag starts right after the tag, so the
# two pieces are usually contiguous in RAM.
#
# Now the appends collect a pending run: a piece that starts where the run ends extends it; otherwise
# the run is copied with one insert and the piece starts a new run. The run is copied before anything
# reads the buffer (right after the tag walk; nothing writes guest memory during the walk). Same bytes
# in the same order.
#
# Also: the per-tag zero-matrix diagnostic switch (a function-local static, so a thread-safe-init check
# for every tag) now uses the chain's lateFillDiag, which is the same expression (PS2X_FRAMESTATS set).
#
# PS2X_DMA_RUN=0: one insert per piece (steady). =2: check mode: the buffer is also built the old way
# and compared ("[dma-run] check ...").
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
steady = work / 'claude-steady'
s = (steady / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')
assert 'claude-dmarun' not in s


def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:80], s.count(old))
    s = s.replace(old, new)


sub('''bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)
{''', '''// claude-dmarun: see patch_dmarun.py.
static int dmaRunModeRead()
{
    const char *v = std::getenv("PS2X_DMA_RUN");
    const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
    std::fprintf(stderr, "[dma-run] chain DMA copies contiguous pieces in one go: %s (PS2X_DMA_RUN=%d)\\n",
                 m == 0 ? "off" : (m == 2 ? "on, checked against piece by piece" : "on"), m);
    return m;
}
static const int g_dmaRunMode = dmaRunModeRead();
static uint64_t g_dmaRunChains = 0, g_dmaRunPieces = 0, g_dmaRunCopies = 0, g_dmaRunBytes = 0, g_dmaRunBad = 0;

bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)
{''')

sub('''                    auto appendData = [&](uint32_t srcAddr, uint32_t qwCount)
                    {''', '''                    // claude-dmarun: pieces collect into a pending run, copied when a gap comes.
                    const int runMode = g_dmaRunMode;
                    uintptr_t runStart = 0u;
                    size_t runBytes = 0u;
                    std::vector<uint8_t> chainOld; // check mode: built piece by piece
                    auto flushRun = [&]()
                    {
                        if (runBytes != 0u)
                        {
                            const uint8_t *p = reinterpret_cast<const uint8_t *>(runStart);
                            chainBuf.insert(chainBuf.end(), p, p + runBytes);
                            ++g_dmaRunCopies;
                            runBytes = 0u;
                        }
                    };
                    auto dmaAppend = [&](const uint8_t *p, size_t n)
                    {
                        if (runMode == 0)
                        {
                            chainBuf.insert(chainBuf.end(), p, p + n);
                            return;
                        }
                        ++g_dmaRunPieces;
                        g_dmaRunBytes += n;
                        if (runMode == 2)
                            chainOld.insert(chainOld.end(), p, p + n);
                        const uintptr_t at = reinterpret_cast<uintptr_t>(p);
                        if (runBytes != 0u && runStart + runBytes == at)
                        {
                            runBytes += n;
                            return;
                        }
                        flushRun();
                        runStart = at;
                        runBytes = n;
                    };

                    auto appendData = [&](uint32_t srcAddr, uint32_t qwCount)
                    {''')
sub('''                            chainBuf.insert(chainBuf.end(), base2 + src, base2 + src + chunk);''',
    '''                            dmaAppend(base2 + src, chunk); // claude-dmarun''')
sub('''                        chainBuf.insert(chainBuf.end(), localBase + tagPhys + 8u, localBase + tagPhys + 16u);''',
    '''                        dmaAppend(localBase + tagPhys + 8u, 8u); // claude-dmarun''')
sub('''                            static const bool zeroDiag = std::getenv("PS2X_FRAMESTATS") != nullptr;''',
    '''                            const bool zeroDiag = lateFillDiag; // claude-dmarun: same switch, no per-tag init check''')
sub('''                    if (tagsProcessed >= kMaxChainTags)
                    {''', '''                    if (runMode != 0) // claude-dmarun: the last run, before anything reads the buffer
                    {
                        const size_t before = chainBuf.size();
                        flushRun();
                        ++g_dmaRunChains;
                        if (runMode == 2)
                        {
                            const size_t startAt = chainBuf.size() - chainOld.size();
                            const bool same = chainBuf.size() >= chainOld.size() && before <= chainBuf.size() &&
                                              std::memcmp(chainBuf.data() + startAt, chainOld.data(), chainOld.size()) == 0;
                            if (!same && ++g_dmaRunBad <= 20u)
                                std::fprintf(stderr, "[dma-run] check MISMATCH channel=%08x: %zu bytes vs %zu piece by piece\\n",
                                             channelBase, chainBuf.size(), chainOld.size());
                            if ((g_dmaRunChains & (g_dmaRunChains - 1u)) == 0u && g_dmaRunChains >= 1024u)
                                std::fprintf(stderr, "[dma-run] check %llu chains, %llu mismatches, %llu pieces -> %llu copies, %.1f MB\\n",
                                             static_cast<unsigned long long>(g_dmaRunChains), static_cast<unsigned long long>(g_dmaRunBad),
                                             static_cast<unsigned long long>(g_dmaRunPieces), static_cast<unsigned long long>(g_dmaRunCopies),
                                             static_cast<double>(g_dmaRunBytes) / 1048576.0);
                        }
                    }

                    if (tagsProcessed >= kMaxChainTags)
                    {''')

(here / 'PS2_MEMORY.cpp').write_text(s, encoding='utf-8')
print('wrote', here / 'PS2_MEMORY.cpp')
