# patch_clutring.py: claude-ownz's GS_FRONTEND.cpp with fewer palette (CLUT) waits on the GS thread.
# Step 1 (here): a CLUT load that reads nothing (CLD 4/5 with the CBP kept, or a palette format the backend does
# not load) runs at once instead of after a fence; the GS thread keeps the backend's two CBP registers to know.
# PS2X_GS_CLUT_SKIP=0 = as before.
# Step 2 (patch_ring.py): a load whose source queued work still writes takes the palette from the ring upload
# that wrote it, instead of waiting for all queued drawing. PS2X_GS_CLUT_FORWARD=0 = step 1 only,
# PS2X_GS_CLUT_CHECK=1 = also load every palette taken from an upload the old way and compare (check mode).
from pathlib import Path
here = Path(__file__).resolve().parent
src = here.parent / 'claude-ownz'


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


s = (src / 'GS_FRONTEND.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')

# Mirror of GSCpuBackend's two CBP registers, kept in execute (every path that runs a CLUT load).
s = sub(s, '''            case Kind::LoadClut:
                m_inner->LoadClut(c.tex0, c.texclut);
                break;''', '''            case Kind::LoadClut:
                clutMirror(c.tex0); // claude-clutring
                m_inner->LoadClut(c.tex0, c.texclut);
                break;''')

s = sub(s, '''            m_uploadCpu.Reset(); // claude-gsupload
''', '''            m_uploadCpu.Reset(); // claude-gsupload
            m_feCbp[0] = m_feCbp[1] = 0u; // claude-clutring
''')

s = sub(s, '''        GSCpuBackend m_uploadCpu;''', '''        uint32_t m_feCbp[2] = {0u, 0u}; // claude-clutring: GSCpuBackend's CLUT CBP registers
        GSCpuBackend m_uploadCpu;''')

s = sub(s, '''            uint64_t overlapped = 0;       // async: commands run while draws were queued''',
        '''            uint64_t overlapped = 0;       // async: commands run while draws were queued
            uint64_t clutSkip = 0;         // claude-clutring: CLUT loads that read nothing, run without a wait''')

s = sub(s, '''                      << " async: overlapped=" << m_stats.overlapped << " deferred=" << m_stats.deferredBatches''',
        '''                      << " async: overlapped=" << m_stats.overlapped << " clutskip=" << m_stats.clutSkip << " deferred=" << m_stats.deferredBatches''')

s = sub(s, '''        // claude-gsupload: could GSCpuBackend::LoadClut load anything with this TEX0?''', '''        // claude-clutring
        static bool clutSkipOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_SKIP");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-clut] palette loads that read nothing %s\\n",
                             enabled ? "run without waiting for queued drawing" : "wait as before (PS2X_GS_CLUT_SKIP=0)");
                return enabled;
            }();
            return on;
        }
        // GSCpuBackend::LoadClut's CBP register updates, without the load.
        void clutMirror(const GSTex0Reg &t)
        {
            if (!clutLoads(t))
                return;
            if (t.cld == 2u || t.cld == 4u)
                m_feCbp[0] = static_cast<uint32_t>(t.cbp);
            else if (t.cld == 3u || t.cld == 5u)
                m_feCbp[1] = static_cast<uint32_t>(t.cbp);
        }
        // True if GSCpuBackend::LoadClut would read no memory with this TEX0 now.
        bool clutReadsNothing(const GSTex0Reg &t) const
        {
            if (!clutLoads(t))
                return true;
            if (t.cld == 4u && m_feCbp[0] == static_cast<uint32_t>(t.cbp))
                return true;
            if (t.cld == 5u && m_feCbp[1] == static_cast<uint32_t>(t.cbp))
                return true;
            const bool sixteen = t.cpsm == GS_PSM_CT16 || t.cpsm == GS_PSM_CT16S;
            const bool thirtyTwo = t.cpsm == GS_PSM_CT32 || t.cpsm == GS_PSM_CT24;
            return !sixteen && !thirtyTwo;
        }
        // claude-gsupload: could GSCpuBackend::LoadClut load anything with this TEX0?''')

s = sub(s, '''                                if (ringOps() && !clutLoads(c.tex0))
                                    break;
                                const Footprint f = clutFootprint(c);
                                runCommand(c, &f);''', '''                                if (ringOps() && !clutLoads(c.tex0))
                                    break;
                                const Footprint f = clutFootprint(c);
                                if (clutSkipOn() && clutReadsNothing(c.tex0))
                                {
                                    ++m_stats.clutSkip; // claude-clutring: no memory read, so no wait
                                    execute(c);
                                }
                                else
                                    runCommand(c, &f);''')

import importlib.util as _u
_spec = _u.spec_from_file_location('patch_ring', here / 'patch_ring.py'); _m = _u.module_from_spec(_spec); _spec.loader.exec_module(_m)
s = _m.apply(s, sub)

(here / 'GS_FRONTEND.cpp').write_text(s, encoding='utf-8')
# This folder's copy of the port's gs_cpu_backend.h with SetClutUnlocked (build_clutring.py puts inc first).
hdr = Path(r'C:\shc\port\ps2xRuntime\include\runtime\gs\gs_cpu_backend.h').read_text(encoding='utf-8')
hold = """    void CopyClutUnlocked(std::array<uint16_t, 512> &out) const { out = m_clut; }
"""
assert hdr.count(hold) == 1, 'gs_cpu_backend.h changed'
hdr = hdr.replace(hold, hold + """    // claude-clutring (experiment copy of this header): set the CLUT and its two CBP registers; GS thread only,
    // while no draw uses the current CLUT.
    void SetClutUnlocked(const std::array<uint16_t, 512> &clut, uint32_t cbp0, uint32_t cbp1)
    {
        m_clut = clut;
        m_clutCbp[0] = cbp0;
        m_clutCbp[1] = cbp1;
    }
""")
(here / 'inc' / 'runtime' / 'gs').mkdir(parents=True, exist_ok=True)
(here / 'inc' / 'runtime' / 'gs' / 'gs_cpu_backend.h').write_text(hdr, encoding='utf-8')
print('patched')
