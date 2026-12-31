"""Puts a recorder into a copy of gs_frontend.cpp: a game built with it can write down everything the graphics part is given.

  py tools/dev/testbuild.py game --name record --record        builds out/test/bin/SHC-record.exe (it uses this file by itself)
  py tools/dev/picture/recorder.py <gs_frontend.cpp> <out>     only the changed source
The game then takes PS2X_GS_RECORD=<file>, PS2X_GS_RECORD_AT=<seconds after the start>, PS2X_GS_RECORD_SECS=<length, 6>, for example
  py tools/dev/run/play.py --exe out/test/bin/SHC-record.exe --save <save> --disc 2 --pad tools/dev/run/pads/final-boss.pad --secs 200
     --env "PS2X_GS_RECORD=C:\\rec\\boss.rec;PS2X_GS_RECORD_AT=140;PS2X_GS_RECORD_SECS=8"
About 1 GB for 8 seconds of a battle, so the disk must be quick. Play it with recplay (testbuild.py recplay). A recording fits only
builds whose class GS (gs_frontend.h) is the same. Without PS2X_GS_RECORD nothing is written: one test of a number per packet."""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ON = '    if (g_recStage.load(std::memory_order_relaxed) != 0) // recorder\n'
VSYNC = '// VBlank hook for the threaded GS (called by EeScheduler on the game thread).\n'


def packet(kind):
    return (ON + f'        GSRecorder::get().packet(gsrec::{kind}, data, sizeBytes, m_ctx, static_cast<size_t>(reinterpret_cast<const char *>(&m_vtxIndex + 1) - reinterpret_cast<const char *>(m_ctx)),\n'
            '                                 m_localMemoryStorage, m_localMemorySize, *m_backend);\n')


def other(*lines):
    return ON + '    {\n' + ''.join(f'        {l}\n' for l in lines) + '    }\n'


def changes():
    """[(text in gs_frontend.cpp, text put before its last part or in its place)]"""
    head = (HERE / 'gsrec.h').read_text(encoding='utf-8').split('#pragma once\n')[1]
    guard = '    if (!data || sizeBytes < 16 || !m_backend)\n        return;\n'
    guard2 = '    if (!data || sizeBytes < 16u || !m_backend)\n        return false;\n'
    lock = '    StateLock lock(m_stateMutex);\n'
    return [
        (VSYNC, '#include <malloc.h>\n#include <string>\n' + head + (HERE / 'recorder.inc').read_text(encoding='utf-8') + VSYNC),
        ('        static bool markPresentEnabled()\n        {\n', '''        // recorder: the palette and its two CBP registers; call right after drain().
        void recordState(std::array<uint16_t, 512> &clut, uint32_t cbp[2])
        {
            std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
            m_cpu->CopyClutUnlocked(clut);
            cbp[0] = m_feCbp[0];
            cbp[1] = m_feCbp[1];
        }

        static bool markPresentEnabled()
        {
'''),
        ('        backend->PushVsyncMark(regs);\n', '    {\n    ' + ON + '            GSRecorder::get().vsync(regs);\n        backend->PushVsyncMark(regs);\n    }\n'),
        (guard + '\n    if (tryProcess', guard + packet('Gif') + '\n    if (tryProcess'),
        (guard2 + '\n    if (!validate', guard2 + packet('GifPacked') + '\n    if (!validate'),
        (lock + '    writeRegisterUnlocked(regAddr, value);\n', lock + other('GSRecorder::get().other(gsrec::Reg, regAddr, &value, 8u);') + '    writeRegisterUnlocked(regAddr, value);\n'),
        (lock + '    uploadImageNativeUnlocked(', lock + other('const uint64_t r[4] = {bitbltbuf, trxpos, trxreg, trxdir};',
                                                             'GSRecorder::get().other(gsrec::Image, 0u, r, 32u, data, data ? sizeBytes : 0u);') + '    uploadImageNativeUnlocked('),
        *[(line, other(*rec) + line) for line, rec in (
            ('    return m_backend && m_backend->ClearFramebuffer(m_ctx[', ['GSRecorder::get().other(gsrec::Clear, static_cast<uint8_t>(contextIndex != 0u), &rgba, 4u);']),
            ('    return m_backend && m_backend->ClearFramebuffer(activeContext(), rgba);', ['GSRecorder::get().other(gsrec::ClearActive, 0u, &rgba, 4u);']),
            ('    return m_backend ? m_backend->ConsumeLocalToHostBytes(dst, maxBytes) : 0u;', ['GSRecorder::get().other(gsrec::Consume, 0u, &maxBytes, 4u);']),
            ('    return m_backend ? m_backend->ReadVram(psm, base, bw, x, y) : 0u;', ['const uint32_t r[5] = {psm, base, bw, x, y};', 'GSRecorder::get().other(gsrec::Read, 0u, r, 20u);']),
            ('    if (m_backend)\n        m_backend->WriteVram(psm, base, bw, x, y, value);', ['const uint32_t r[6] = {psm, base, bw, x, y, value};', 'GSRecorder::get().other(gsrec::Write, 0u, r, 24u);']))],
    ]


def patch(text):
    text = text.replace('\r\n', '\n')
    for old, new in changes():
        if text.count(old) != 1:
            raise ValueError(f'gs_frontend.cpp has changed: the recorder looks for this once and finds it {text.count(old)} times: {old.strip().splitlines()[-1].strip()}')
        text = text.replace(old, new)
    return text


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit('-h' not in sys.argv and '--help' not in sys.argv)
    try:
        Path(sys.argv[2]).write_text(patch(Path(sys.argv[1]).read_text(encoding='utf-8')), encoding='utf-8', newline='\n')
    except (OSError, ValueError) as e:
        sys.exit(f'STOPPED: {e}')
