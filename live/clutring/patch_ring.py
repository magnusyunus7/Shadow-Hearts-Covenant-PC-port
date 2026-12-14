# patch_ring.py (step 2, run by patch_clutring.py after step 1): a palette just uploaded is taken from the upload.
# A CLUT load whose source pages queued work still writes waited for all queued drawing (a fence) so the backend
# could read the palette from memory. When the latest queued work that writes those pages is a ring upload that
# wrote the whole palette from its first byte (a 16x16 or 8x2 CT32/CT16 rectangle at CBP, as this game uploads its
# palettes), the GS thread takes the entries from that upload's data instead and sets them in the backend
# (SetClutUnlocked, from this folder's copy of gs_cpu_backend.h), with no wait. Anything else waits as before.
# PS2X_GS_CLUT_FORWARD=0 = as before; PS2X_GS_CLUT_CHECK=1 = also load every such palette the old way (after the
# fence) and compare.

HELPERS = r'''        // The palette entries GSCpuBackend::LoadClutUnlocked writes for this TEX0 (none if it reads nothing).
        static void clutEntries(const GSTex0Reg &t, std::vector<uint16_t> &out)
        {
            out.clear();
            const bool fourBit = t.psm == GS_PSM_T4 || t.psm == GS_PSM_T4HL || t.psm == GS_PSM_T4HH;
            const bool sixteen = t.cpsm == GS_PSM_CT16 || t.cpsm == GS_PSM_CT16S;
            const bool thirtyTwo = t.cpsm == GS_PSM_CT32 || t.cpsm == GS_PSM_CT24;
            if (!sixteen && !thirtyTwo)
                return;
            const uint32_t entryCount = fourBit ? 16u : 256u;
            const uint32_t destinationBase = (static_cast<uint32_t>(t.csa) & (sixteen ? 0x1Fu : 0x0Fu)) << 4u;
            const bool suffix = t.csm == 0u && thirtyTwo && !fourBit;
            for (uint32_t entry = suffix ? destinationBase : 0u; entry < entryCount; ++entry)
            {
                const uint32_t d = (suffix ? entry : destinationBase + entry) & (sixteen ? 0x1FFu : 0x0FFu);
                out.push_back(static_cast<uint16_t>(d));
                if (!sixteen)
                    out.push_back(static_cast<uint16_t>(d + 256u));
            }
        }
        // Fills read[] with the palette entries queued uploads hold: each from the newest upload of the palette
        // that has it (indices to fromUp). False = wait as before (also when some entries are only in memory).
        bool clutForward(const Command &c, const Footprint &f, std::array<uint16_t, 512> &read,
                         std::vector<uint16_t> &fromUp, bool &partial)
        {
            fromUp.clear();
            partial = false;
            if (!clutForwardOn())
                return false;
            if (c.tex0.csm != 0u) { ++m_fwdWhy[1]; return false; }
            if (footConflicts(f, m_q)) { ++m_fwdWhy[5]; return false; }
            const uint32_t cpsm = c.tex0.cpsm;
            const bool sixteen = cpsm == GS_PSM_CT16 || cpsm == GS_PSM_CT16S;
            if (!(sixteen || cpsm == GS_PSM_CT32)) { ++m_fwdWhy[4]; return false; }
            const bool fourBit = c.tex0.psm == GS_PSM_T4 || c.tex0.psm == GS_PSM_T4HL || c.tex0.psm == GS_PSM_T4HH;
            const uint32_t entryCount = fourBit ? 16u : 256u;
            const uint32_t destinationBase = (static_cast<uint32_t>(c.tex0.csa) & (sixteen ? 0x1Fu : 0x0Fu)) << 4u;
            const bool suffix = !sixteen && !fourBit;
            const uint32_t first = suffix ? destinationBase : 0u, bpp = sixteen ? 2u : 4u;
            std::array<bool, 256> have{};
            uint32_t left = entryCount - first, fromUploads = 0;
            const uint64_t done = doneRuns();
            for (size_t i = m_epochs.size(); left && i-- > 0;)
            {
                const Epoch &e = m_epochs[i];
                if (!footConflicts(f, e.f))
                    continue;
                if (e.end <= done)
                    break; // this and all before it are in memory
                const PostedRun &r = m_ring[(e.end - 1u) % kRingSize];
                const GSTransferCommand &x = r.transfer;
                if (r.op == RingOp::Upload && uploadMissesClut(x, c.tex0))
                    ++m_fwdSkip; // another palette in the same page
                else if (r.op == RingOp::Upload && r.cmd && r.xferFirst && x.bitbltbuf.dpsm == cpsm && x.bitbltbuf.dbp == c.tex0.cbp &&
                         x.trxpos.dsax == 0u && x.trxpos.dsay == 0u && x.trxpos.dir == 0u && x.direction == 0u &&
                         x.trxreg.rrw != 0u && x.trxreg.rrh != 0u)
                {
                    const uint32_t w = x.trxreg.rrw, h = x.trxreg.rrh;
                    const std::vector<uint8_t> &d = r.cmd->data;
                    for (uint32_t entry = first; entry < entryCount; ++entry)
                    {
                        const uint32_t k = entry - first;
                        if (have[k])
                            continue;
                        const uint32_t si = (entry & ~0x18u) | ((entry & 0x08u) << 1u) | ((entry & 0x10u) >> 1u);
                        const uint32_t px = si & 0x0Fu, py = si >> 4u;
                        if (px >= w || py >= h)
                            continue; // not in this upload
                        if ((size_t(py) * w + px + 1u) * bpp > d.size()) { ++m_fwdWhy[8]; return false; } // in a later piece
                        const uint8_t *q = d.data() + (size_t(py) * w + px) * bpp;
                        const uint32_t dst = (suffix ? entry : destinationBase + entry) & (sixteen ? 0x1FFu : 0x0FFu);
                        read[dst] = static_cast<uint16_t>(q[0] | (q[1] << 8));
                        fromUp.push_back(static_cast<uint16_t>(dst));
                        if (!sixteen)
                        {
                            read[dst + 256u] = static_cast<uint16_t>(q[2] | (q[3] << 8));
                            fromUp.push_back(static_cast<uint16_t>(dst + 256u));
                        }
                        have[k] = true;
                        --left;
                    }
                    ++fromUploads;
                }
                else
                {
                    ++m_fwdWhy[r.op == RingOp::Upload ? 3 : 0];
                    if (m_fwdShown < 12u && r.op == RingOp::Upload)
                    {
                        ++m_fwdShown;
                        std::fprintf(stderr, "[gs-clut] no forward: cbp=%u cpsm=%u psm=%u csa=%u | upload dbp=%u dbw=%u dpsm=%u pos=%u,%u size=%ux%u dir=%u\n",
                                     unsigned(c.tex0.cbp), cpsm, unsigned(c.tex0.psm), unsigned(c.tex0.csa), unsigned(x.bitbltbuf.dbp), unsigned(x.bitbltbuf.dbw),
                                     unsigned(x.bitbltbuf.dpsm), unsigned(x.trxpos.dsax), unsigned(x.trxpos.dsay), unsigned(x.trxreg.rrw), unsigned(x.trxreg.rrh), unsigned(x.trxpos.dir));
                    }
                    return false;
                }
                // Draws of this batch come before its upload: they may have written the entries still to find.
                if (left && footConflicts(f, e.q)) { ++m_fwdWhy[7]; return false; }
            }
            if (!fromUploads) { ++m_fwdWhy[6]; return false; }
            // Entries no queued upload holds would come from memory; check mode found such palettes differ (the
            // backend reads memory through its page cache), so those still wait.
            if (left != 0u) { ++m_fwdPartial; return false; }
            return true;
        }
        // True if the upload x writes none of the blocks a palette at tex0.cbp is read from (cbp .. cbp+3 at most).
        static bool uploadMissesClut(const GSTransferCommand &x, const GSTex0Reg &tex0)
        {
            const uint32_t dp = x.bitbltbuf.dpsm;
            if (!(dp == GS_PSM_CT32 || dp == GS_PSM_CT24 || dp == GS_PSM_CT16 || dp == GS_PSM_CT16S) || x.direction != 0u ||
                x.trxpos.dsax != 0u || x.trxpos.dsay != 0u || x.trxpos.dir != 0u || x.trxreg.rrw > 16u || x.trxreg.rrh > 16u)
                return false;
            // Up to 16x16 from the start: CT32/CT24 blocks dbp+0..3, CT16 dbp+0..1, all in dbp's page.
            const uint32_t ub = x.bitbltbuf.dbp, cb = tex0.cbp;
            return ub > cb + 3u || ub + 3u < cb;
        }
        static bool clutCheckOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_CHECK");
                const bool enabled = v && v[0] == '1';
                if (enabled)
                    std::fprintf(stderr, "[gs-clut] check mode: palettes taken from uploads are also loaded the old way and compared\n");
                return enabled;
            }();
            return on;
        }
        static bool clutForwardOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_FORWARD");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-clut] a palette just uploaded %s\n",
                             enabled ? "is taken from the upload's data" : "waits for queued drawing (PS2X_GS_CLUT_FORWARD=0)");
                return enabled;
            }();
            return on;
        }
'''


def apply(s, sub):
    s = sub(s, '''        // GSCpuBackend::LoadClut's CBP register updates, without the load.''', HELPERS + '''        // GSCpuBackend::LoadClut's CBP register updates, without the load.''')
    s = sub(s, '''            std::vector<std::array<uint16_t, 512>> cluts;
            uint32_t stripUnion = 0;''', '''            std::vector<std::array<uint16_t, 512>> cluts;
            bool xferFirst = false; // claude-clutring: Upload: first data of its transfer
            uint32_t stripUnion = 0;''')
    s = sub(s, '''        GSCpuBackend m_uploadCpu;''', '''        size_t m_xferSeen = 0; // claude-clutring: bytes of the current host-to-local transfer so far
        uint64_t m_fwdWhy[9]{};
        uint64_t m_fwdSkip = 0; // claude-clutring: uploads of another palette in the same page passed over
        uint64_t m_fwdPartial = 0; // claude-clutring: palettes only partly in queued uploads (they wait)  // claude-clutring: why a palette was not taken from an upload
        uint32_t m_fwdShown = 0;
        uint64_t m_clutChecks = 0, m_clutBad = 0;
        GSCpuBackend m_uploadCpu;''')
    s = sub(s, '''            uint64_t clutSkip = 0;         // claude-clutring: CLUT loads that read nothing, run without a wait''',
            '''            uint64_t clutSkip = 0;         // claude-clutring: CLUT loads that read nothing, run without a wait
            uint64_t clutFwd = 0;          // claude-clutring: palettes taken from an upload, no wait''')
    s = sub(s, '''<< " clutskip=" << m_stats.clutSkip << " deferred="''',
            '''<< " clutskip=" << m_stats.clutSkip << " clutfwd=" << m_stats.clutFwd << " fwdwhy=" << m_fwdWhy[0] << "," << m_fwdWhy[1] << "," << m_fwdWhy[2] << "," << m_fwdWhy[3] << "," << m_fwdWhy[4] << "," << m_fwdWhy[5] << "," << m_fwdWhy[6] << "," << m_fwdWhy[7] << "," << m_fwdWhy[8] << " fwdskip=" << m_fwdSkip << " fwdpartial=" << m_fwdPartial << " clutcheck=" << m_clutChecks << "/" << m_clutBad << " deferred="''')
    # the LoadClut case
    s = sub(s, '''                                if (clutSkipOn() && clutReadsNothing(c.tex0))
                                {
                                    ++m_stats.clutSkip; // claude-clutring: no memory read, so no wait
                                    execute(c);
                                }
                                else
                                    runCommand(c, &f);''', '''                                std::array<uint16_t, 512> read;
                                static thread_local std::vector<uint16_t> fromUp;
                                bool partial = false;
                                if (clutSkipOn() && clutReadsNothing(c.tex0))
                                {
                                    ++m_stats.clutSkip; // claude-clutring: no memory read, so no wait
                                    execute(c);
                                }
                                else if (clutForwardOn() && conflictsAny(f) && clutForward(c, f, read, fromUp, partial))
                                {
                                    // claude-clutring: entries from the upload that wrote them, no wait
                                    ++m_stats.clutFwd;
                                    std::array<uint16_t, 512> cur;
                                    if (partial)
                                        execute(c); // the entries no queued work writes, from memory now
                                    else
                                        clutMirror(c.tex0);
                                    m_cpu->CopyClutUnlocked(cur);
                                    for (uint16_t i : fromUp)
                                        cur[i] = read[i];
                                    if (clutCheckOn())
                                    {
                                        runCommand(c, &f); // the old way: wait, then load from memory
                                        std::array<uint16_t, 512> old;
                                        m_cpu->CopyClutUnlocked(old);
                                        ++m_clutChecks;
                                        if (old != cur && m_clutBad++ < 10u)
                                            std::fprintf(stderr, "[gs-clut] CHECK: palette at cbp=%u taken from the upload differs from the one loaded\\n",
                                                         unsigned(c.tex0.cbp));
                                    }
                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                }
                                else
                                    runCommand(c, &f);''')
    s = sub(s, '''                                            slot.transfer = m_lastTransfer;
                                        });
                                        break;''', '''                                            slot.transfer = m_lastTransfer;
                                            slot.xferFirst = m_xferSeen == 0u; // claude-clutring: first data of the transfer
                                        });
                                        m_xferSeen += c.data.size(); // claude-clutring
                                        break;''')
    s = sub(s, '''                                    m_xfer = Xfer::Immediate;
                                }
                                runCommand(c, &f);''', '''                                    m_xfer = Xfer::Immediate;
                                }
                                m_xferSeen += c.data.size(); // claude-clutring
                                runCommand(c, &f);''')
    s = sub(s, '''                                    m_xfer = Xfer::Fresh;
''', '''                                    m_xfer = Xfer::Fresh;
                                    m_xferSeen = 0u; // claude-clutring
''')
    s = sub(s, '''            uint64_t end; // finished once every strip has passed this many runs
            Footprint f;''', '''            uint64_t end; // finished once every strip has passed this many runs
            Footprint f;
            Footprint q; // claude-clutring: of that, the draws before the op alone''')
    s = sub(s, '''            Epoch e{index + 1u, m_q};''', '''            Epoch e{index + 1u, m_q, m_q};''')
    return s
