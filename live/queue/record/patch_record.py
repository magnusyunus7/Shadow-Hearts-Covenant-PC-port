"""patch_record.py <in> <out>: front end: PS2X_GS_RECORD=<file> writes the packets the GS is given to a file, for recbench.exe (gsrec.h, record.inc). Off without it:
one test of a number per packet."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; s=Path(sys.argv[1]).read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
inc=(h/'gsrec.h').read_text().split('#pragma once\n')[1]
sub("""// VBlank hook for the threaded GS (called by EeScheduler on the game thread).
""","#include <malloc.h>\n#include <string>\n// gsrec.h\n"+inc+(h/'record.inc').read_text()+"""// VBlank hook for the threaded GS (called by EeScheduler on the game thread).
""")
sub("""        static bool markPresentEnabled()
        {
""","""        // claude-swrec: the palette and its two CBP registers; call right after drain().
        void recordState(std::array<uint16_t, 512> &clut, uint32_t cbp[2])
        {
            std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
            m_cpu->CopyClutUnlocked(clut);
            cbp[0] = m_feCbp[0];
            cbp[1] = m_feCbp[1];
        }

        static bool markPresentEnabled()
        {
""")
sub("""        backend->PushVsyncMark(regs);
""","""    {
        if (g_recStage.load(std::memory_order_relaxed) != 0) // claude-swrec
            GSRecorder::get().vsync(regs);
        backend->PushVsyncMark(regs);
    }
""")
PK="""    if (g_recStage.load(std::memory_order_relaxed) != 0) // claude-swrec
        GSRecorder::get().packet(gsrec::%s, data, sizeBytes, m_ctx, static_cast<size_t>(reinterpret_cast<const char *>(&m_vtxIndex + 1) - reinterpret_cast<const char *>(m_ctx)),
                                 m_localMemoryStorage, m_localMemorySize, *m_backend);
"""
sub("""    if (!data || sizeBytes < 16 || !m_backend)
        return;

    if (tryProcess""","""    if (!data || sizeBytes < 16 || !m_backend)
        return;
"""+PK%'Gif'+"""
    if (tryProcess""")
sub("""    if (!data || sizeBytes < 16u || !m_backend)
        return false;

    if (!validate""","""    if (!data || sizeBytes < 16u || !m_backend)
        return false;
"""+PK%'GifPacked'+"""
    if (!validate""")
def rec(call): return "    if (g_recStage.load(std::memory_order_relaxed) != 0) // claude-swrec\n    {\n"+''.join('        '+l+'\n' for l in call)+"    }\n"
sub("""    StateLock lock(m_stateMutex);
    writeRegisterUnlocked(regAddr, value);
""","""    StateLock lock(m_stateMutex);
"""+rec(["GSRecorder::get().other(gsrec::Reg, regAddr, &value, 8u);"])+"""    writeRegisterUnlocked(regAddr, value);
""")
sub("""    StateLock lock(m_stateMutex);
    uploadImageNativeUnlocked(""","""    StateLock lock(m_stateMutex);
"""+rec(["const uint64_t r[4] = {bitbltbuf, trxpos, trxreg, trxdir};","GSRecorder::get().other(gsrec::Image, 0u, r, 32u, data, data ? sizeBytes : 0u);"])+"""    uploadImageNativeUnlocked(""")
sub("""    return m_backend && m_backend->ClearFramebuffer(m_ctx[""",rec(["GSRecorder::get().other(gsrec::Clear, static_cast<uint8_t>(contextIndex != 0u), &rgba, 4u);"])+"""    return m_backend && m_backend->ClearFramebuffer(m_ctx[""")
sub("""    return m_backend && m_backend->ClearFramebuffer(activeContext(), rgba);""",rec(["GSRecorder::get().other(gsrec::ClearActive, 0u, &rgba, 4u);"])+"""    return m_backend && m_backend->ClearFramebuffer(activeContext(), rgba);""")
sub("""    return m_backend ? m_backend->ConsumeLocalToHostBytes(dst, maxBytes) : 0u;""",rec(["GSRecorder::get().other(gsrec::Consume, 0u, &maxBytes, 4u);"])+"""    return m_backend ? m_backend->ConsumeLocalToHostBytes(dst, maxBytes) : 0u;""")
sub("""    return m_backend ? m_backend->ReadVram(psm, base, bw, x, y) : 0u;""",rec(["const uint32_t r[5] = {psm, base, bw, x, y};","GSRecorder::get().other(gsrec::Read, 0u, r, 20u);"])+"""    return m_backend ? m_backend->ReadVram(psm, base, bw, x, y) : 0u;""")
sub("""    if (m_backend)
        m_backend->WriteVram(psm, base, bw, x, y, value);""",rec(["const uint32_t r[6] = {psm, base, bw, x, y, value};","GSRecorder::get().other(gsrec::Write, 0u, r, 24u);"])+"""    if (m_backend)
        m_backend->WriteVram(psm, base, bw, x, y, value);""")
Path(sys.argv[2]).write_text(s,encoding='utf-8',newline='\n'); print('patched')
