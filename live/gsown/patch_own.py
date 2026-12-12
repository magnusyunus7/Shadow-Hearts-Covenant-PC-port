# patch_own.py: copies of claude-gsupload's GS_FRONTEND.cpp and GS_CPU_BACKEND.cpp in which a draw that
# reads its own target no longer stops the GS thread: it goes into the helper ring and whichever
# helper gets there last draws it (PS2X_GS_OWN_RING=0 = as before).
from pathlib import Path
here = Path(__file__).resolve().parent
src = here.parent / 'claude-gsupload'


def read(p):
    return p.read_text(encoding='utf-8').replace('\r\n', '\n')


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


s = read(src / 'GS_CPU_BACKEND.cpp')
s = sub(s, 'thread_local GSMem::TexturePageCache *t_textureCache = nullptr;',
        'thread_local GSMem::TexturePageCache *t_textureCache = nullptr;\n'
        '    thread_local GSMem::TexturePageCache *t_serialCache = nullptr; // claude-gsown: instead of m_texturePageCache')
s = sub(s, 'GSMem::TexturePageCache &cache = t_textureCache ? *t_textureCache : m_texturePageCache;',
        'GSMem::TexturePageCache &cache = t_textureCache ? *t_textureCache : t_serialCache ? *t_serialCache : m_texturePageCache;')
s = sub(s, 'drawSerialSpriteParallel(batch, m_vram, m_texturePageCache)', 'drawSerialSpriteParallel(batch, m_vram, t_serialCache ? *t_serialCache : m_texturePageCache)')
s = sub(s, 't_textureCache ? nullptr : &m_texturePageCache', 't_textureCache ? nullptr : t_serialCache ? t_serialCache : &m_texturePageCache', 2)
s = sub(s, 'void ps2x_gsSetDrawRun(uint64_t run)\n', '// claude-gsown: this thread draws as the GS thread does, with this texture page.\n'
        'void ps2x_gsSetSerialCache(void *cache)\n{\n    t_serialCache = static_cast<GSMem::TexturePageCache *>(cache);\n}\n\n'
        'void ps2x_gsSetDrawRun(uint64_t run)\n')
(here / 'GS_CPU_BACKEND.cpp').write_text(s, encoding='utf-8')

s = read(src / 'GS_FRONTEND.cpp')
s = sub(s, 'void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)\n',
        'void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)\nvoid ps2x_gsSetSerialCache(void *cache); // claude-gsown\n')
s = sub(s, 'enum class RingOp : uint8_t { None, Upload, Gpu, Snap, Barrier };', 'enum class RingOp : uint8_t { None, Upload, Gpu, Snap, Barrier, Own };')
s = sub(s, '        static int blockSpin()\n', '''        // claude-gsown
        static bool ownRing()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_OWN_RING");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-own] draws that read their own target %s\\n",
                             enabled ? "go to the helpers in order" : "wait on the GS thread (PS2X_GS_OWN_RING=0)");
                return enabled;
            }();
            return on && ringOps();
        }
        static int blockSpin()
''')
s = sub(s, '''                case RingOp::Snap:
                    takeVsyncSnapshotSlots(*run.cmd, false);
                    break;
''', '''                case RingOp::Snap:
                    takeVsyncSnapshotSlots(*run.cmd, false);
                    break;
                case RingOp::Own:
                {
                    std::lock_guard<std::mutex> lock(m_gpuMutex);
                    if (run.begin) // TEXFLUSH or a CLUT load since the last one
                        m_ownCache.Invalidate();
                    ps2x_gsSetSerialCache(&m_ownCache);
                    try
                    {
                        m_cpu->DrawRowsUnlocked(run.cmd->batch, 0u, 1u, nullptr, run.cluts[0].data());
                    }
                    catch (...)
                    {
                        ps2x_gsSetSerialCache(nullptr);
                        throw;
                    }
                    ps2x_gsSetSerialCache(nullptr);
                    break;
                }
''')
s = sub(s, '''                                const Footprint f = footprintOf(c.batch);
                                ++m_stats.serialOwnTarget;
                                runCommand(c, &f); // single-threaded, as before
''', '''                                const Footprint f = footprintOf(c.batch);
                                ++m_stats.serialOwnTarget;
                                if (ownRing())
                                {
                                    postOp(RingOp::Own, f, [&](PostedRun &slot) {
                                        slot.cmd = &c;
                                        slot.begin = m_ownCacheStale;
                                        slot.cluts.resize(1);
                                        m_cpu->CopyClutUnlocked(slot.cluts[0]);
                                    });
                                    m_ownCacheStale = false;
                                }
                                else
                                    runCommand(c, &f); // single-threaded, as before
''')
s = sub(s, '''                                const Footprint f = clutFootprint(c);
                                runCommand(c, &f);
''', '''                                const Footprint f = clutFootprint(c);
                                runCommand(c, &f);
                                m_ownCacheStale = true;
''')
s = sub(s, '''                                execute(c); // helpers use their own caches, cleared every run
''', '''                                execute(c); // helpers use their own caches, cleared every run
                                m_ownCacheStale = true;
''')
s = sub(s, '        std::atomic<uint64_t> m_opNs[5]{};        // PARSTATS: time in ring work\n        uint64_t m_opCount[5]{};\n',
        '        std::atomic<uint64_t> m_opNs[6]{};        // PARSTATS: time in ring work\n        uint64_t m_opCount[6]{};\n'
        '        GSMem::TexturePageCache m_ownCache;       // claude-gsown: the serial draws\' texture page (ring)\n'
        '        bool m_ownCacheStale = true;              // GS thread: drop it before the next one\n')
(here / 'GS_FRONTEND.cpp').write_text(s, encoding='utf-8')
