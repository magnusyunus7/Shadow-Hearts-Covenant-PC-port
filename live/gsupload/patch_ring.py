# claude-gsupload: texture uploads, GPU sprites and VBlank snapshots that clash with queued draws go
# into the helpers' ring in drawing order instead of stopping the GS thread.
from pathlib import Path
here=Path(__file__).resolve().parent
s=(here.parent/'claude-steady'/'GS_FRONTEND.cpp').read_text(encoding='utf-8')
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)

# ---- ring slots ----
rep('''            uint32_t stripUnion = 0;
        };
        static constexpr uint64_t kRingSize = 64;''','''            uint32_t stripUnion = 0;
            // claude-gsupload: work done once, by whichever thread brings the last strip here; no
            // strip goes past it before it is done.
            RingOp op = RingOp::None;
            std::atomic<uint32_t> opState{0}; // 0 waiting, 1 being done, 2 done
            const Command *cmd = nullptr;
            bool begin = false;
            GSTransferCommand transfer{};
            std::vector<SpriteDraw> sprites;
        };
        struct Epoch
        {
            uint64_t end; // finished once every strip has passed this many runs
            Footprint f;
        };
        std::deque<Epoch> m_epochs;               // posted work before the last ring barrier (GS thread)
        std::atomic<uint64_t> m_wake{0};          // bumped when helpers may have something to do
        GSCpuBackend m_uploadCpu;                 // transfer state of the uploads done in the ring
        std::mutex m_uploadMutex, m_gpuMutex;
        enum class Xfer { Blocked, Fresh, Immediate, Deferred };
        uint64_t m_snapEnd = 0;                   // runs posted up to the last ring snapshot (GS thread)
        Xfer m_xfer = Xfer::Blocked;              // the current host -> local transfer (GS thread)
        std::atomic<bool> m_xferReset{false};
        std::atomic<uint64_t> m_opNs[5]{};        // PARSTATS: time in ring work
        uint64_t m_opCount[5]{};
        static constexpr uint64_t kRingSize = 64;''')
rep('''        static constexpr uint32_t kStrips = 32;

''','''        static constexpr uint32_t kStrips = 32;

        // claude-gsupload
        enum class RingOp : uint8_t { None, Upload, Gpu, Snap, Barrier };
        struct PostedRun;
        static bool ringOps()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_RING_OPS");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ring] uploads, GPU sprites and snapshots that clash with queued draws %s\\n",
                             enabled ? "go to the helpers in order" : "wait on the GS thread (PS2X_GS_RING_OPS=0)");
                return enabled;
            }();
            return on;
        }
        static int blockSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_BLOCK_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 2000;
            }();
            return n;
        }

''')
# ---- helpers ----
rep('''        void drawStrip(uint32_t s, GSMem::TexturePageCache &cache)
        {
            uint64_t r = m_stripDone[s].load(std::memory_order_acquire);
            for (;;)
            {
                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                if (r >= posted)
                    return;
                const PostedRun &run = m_ring[r % kRingSize];
''','''        // Returns whether it got anywhere (a strip can be held up by ring work other strips have yet
        // to reach, or that another thread is doing).
        bool drawStrip(uint32_t s, GSMem::TexturePageCache &cache)
        {
            uint64_t r = m_stripDone[s].load(std::memory_order_acquire);
            const uint64_t start = r;
            for (;;)
            {
                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                if (r >= posted)
                    return r != start;
                PostedRun &run = m_ring[r % kRingSize];
                if (run.op != RingOp::None && run.opState.load(std::memory_order_acquire) != 2u && !doRingOp(run, r))
                    return r != start;
''')
rep('''        void asyncHelperLoop(uint32_t k, uint32_t n)
        {
''','''        // Ring work at index r: true once done. Only the thread that finds every strip there does it.
        bool doRingOp(PostedRun &run, uint64_t r)
        {
            for (uint32_t s = 0; s < kStrips; ++s)
                if (m_stripDone[s].load(std::memory_order_seq_cst) < r)
                    return false;
            uint32_t expected = 0u;
            if (!run.opState.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel))
                return expected == 2u;
            const auto t0 = std::chrono::steady_clock::now();
            try
            {
                switch (run.op)
                {
                case RingOp::Upload:
                {
                    std::lock_guard<std::mutex> lock(m_uploadMutex);
                    if (run.begin)
                        m_uploadCpu.BeginTransfer(run.transfer);
                    const std::vector<uint8_t> &d = run.cmd->data;
                    m_uploadCpu.UploadImage(d.empty() ? nullptr : d.data(), static_cast<uint32_t>(d.size()));
                    break;
                }
                case RingOp::Gpu:
                {
                    std::lock_guard<std::mutex> lock(m_gpuMutex);
                    submitGpuSprites(run.sprites);
                    break;
                }
                case RingOp::Snap:
                    takeVsyncSnapshotSlots(*run.cmd, false);
                    break;
                default:
                    break;
                }
            }
            catch (const std::exception &e)
            {
                std::cerr << "[gs:thread] backend call failed: " << e.what() << std::endl;
            }
            catch (...)
            {
                std::cerr << "[gs:thread] backend call failed" << std::endl;
            }
            m_opNs[static_cast<int>(run.op)].fetch_add(static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                std::memory_order_relaxed);
            run.opState.store(2u, std::memory_order_seq_cst);
            wakeHelpers();
            return true;
        }
        void wakeHelpers()
        {
            m_wake.fetch_add(1u, std::memory_order_seq_cst);
            m_wake.notify_all();
        }

        void asyncHelperLoop(uint32_t k, uint32_t n)
        {
''')
rep('''                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                bool pending = false;
                for (uint32_t i''','''                const uint64_t wake = m_wake.load(std::memory_order_seq_cst);
                bool pending = false, blocked = false;
                for (uint32_t i''')
rep('''                        drawStrip(s, cache);
                        m_stripBusy[s].store(false, std::memory_order_seq_cst);
                        pending = true;
                    }''','''                        const bool moved = drawStrip(s, cache);
                        m_stripBusy[s].store(false, std::memory_order_seq_cst);
                        if (!moved)
                        {
                            // Nothing new: posted in between, or held up by ring work.
                            blocked = true;
                            break;
                        }
                        pending = true;
                    }''')
rep('''                uint64_t now = m_posted.load(std::memory_order_acquire);
                for (int spin = 0, limit = helperSpin(); now == posted && spin < limit; ++spin)
                {
                    _mm_pause();
                    now = m_posted.load(std::memory_order_acquire);
                }
                if (now == posted)
                    m_posted.wait(posted, std::memory_order_acquire);''','''                uint64_t now = m_wake.load(std::memory_order_seq_cst);
                for (int spin = 0, limit = blocked ? std::max(blockSpin(), helperSpin()) : helperSpin(); now == wake && spin < limit; ++spin)
                {
                    _mm_pause();
                    now = m_wake.load(std::memory_order_acquire);
                }
                if (now == wake)
                    m_wake.wait(wake, std::memory_order_seq_cst);''')
# ---- posting ----
rep('''        void postRun()
        {
            if (m_run.empty())
                return;
            const uint64_t index''','''        // claude-gsupload: the next ring slot, free to fill.
        PostedRun &freeSlot(uint64_t index)
        {
            if (index >= kRingSize)
            {
                const auto t0 = std::chrono::steady_clock::now();
                waitDone(index - kRingSize + 1u);
                m_stats.ringSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            return m_ring[index % kRingSize];
        }
        // Posts ring work that every draw queued so far comes before and every later draw after.
        // f: the pages it touches (checked against commands the GS thread runs itself).
        template <class Fill>
        void postOp(RingOp op, const Footprint &f, Fill &&fill)
        {
            postRun();
            const uint64_t index = m_posted.load(std::memory_order_relaxed);
            PostedRun &slot = freeSlot(index);
            slot.draws.clear();
            slot.cluts.clear();
            slot.stripUnion = 0;
            slot.op = op;
            slot.opState.store(0u, std::memory_order_relaxed);
            fill(slot);
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();
            ++m_opCount[static_cast<int>(op)];
            Epoch e{index + 1u, m_q};
            orInto(e.f.w, f.w);
            orInto(e.f.w32, f.w32);
            orInto(e.f.rFull, f.rFull);
            orInto(e.f.rHigh, f.rHigh);
            m_epochs.push_back(e);
            m_q = {};
            m_qHasKey = false;
        }
        static bool footConflicts(const Footprint &f, const Footprint &q)
        {
            return overlaps(f.rFull, q.w) || overlaps(f.rHigh, q.w32) || overlaps(f.w, q.rFull) ||
                   overlaps(f.w32, q.rHigh) || overlaps(f.w, q.w);
        }
        // How many runs every strip has passed.
        uint64_t doneRuns() const
        {
            uint64_t done = ~0ull;
            for (uint32_t s = 0; s < kStrips; ++s)
                done = std::min(done, m_stripDone[s].load(std::memory_order_seq_cst));
            return done;
        }
        // Forgets posted work the helpers have finished.
        void refreshDone()
        {
            const uint64_t done = doneRuns();
            while (!m_epochs.empty() && m_epochs.front().end <= done)
                m_epochs.pop_front();
            const uint64_t posted = m_posted.load(std::memory_order_relaxed);
            if (m_run.empty() && done >= posted)
            {
                m_fenced = posted;
                m_q = {};
                m_qHasKey = false;
            }
        }
        // Does f clash with anything queued or posted and not finished?
        bool conflictsAny(const Footprint &f)
        {
            if (!ringOps())
                return commandConflicts(f);
            for (int pass = 0; pass < 2; ++pass)
            {
                bool hit = footConflicts(f, m_q);
                for (size_t i = 0; !hit && i < m_epochs.size(); ++i)
                    hit = footConflicts(f, m_epochs[i].f);
                if (!hit)
                    return false;
                if (pass == 0)
                    refreshDone();
            }
            return true;
        }

        void postRun()
        {
            if (m_run.empty())
                return;
            const uint64_t index''')
rep('''            slot.stripUnion = m_runStripUnion;
            m_run.clear();''','''            slot.stripUnion = m_runStripUnion;
            slot.op = RingOp::None;
            m_run.clear();''')
rep('''            m_runStripUnion = 0;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            m_posted.notify_all();''','''            m_runStripUnion = 0;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();''')
rep('''            slot.stripUnion = 0;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            m_posted.notify_all();''','''            slot.stripUnion = 0;
            slot.op = RingOp::None;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();''')
rep('''            m_q = {};
            m_qHasKey = false;
        }

        void stopAsyncHelpers()''','''            m_q = {};
            m_qHasKey = false;
            m_epochs.clear();
        }

        void stopAsyncHelpers()''')
# ---- queueDraw ----
rep('''            if (crossesQueued(f))
                fence(kFenceDraw);
            else if (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w))
                fence(kFenceTarget);
''','''            if (ringOps())
            {
                if (crossesQueued(f) || (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w)))
                    postOp(RingOp::Barrier, Footprint{}, [](PostedRun &) {});
            }
            else if (crossesQueued(f))
                fence(kFenceDraw);
            else if (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w))
                fence(kFenceTarget);
''')
# ---- commands ----
rep('''            if (!f || commandConflicts(*f))
            {
                if (!m_run''','''            if (!f || conflictsAny(*f))
            {
                if (!m_run''')
rep('''                m_inner->UploadImage(c.data.empty() ? nullptr : c.data.data(), static_cast<uint32_t>(c.data.size()));
                publishTransfer();''','''            {
                std::lock_guard<std::mutex> lock(m_uploadMutex); // claude-gsupload: one upload at a time (UploadPool)
                m_inner->UploadImage(c.data.empty() ? nullptr : c.data.data(), static_cast<uint32_t>(c.data.size()));
            }
                publishTransfer();''')
rep('''                if (commandConflicts(gpuFootprint))
                    fence(kFenceGpu);
                else
                    ++m_stats.overlapped;
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
''','''                if (conflictsAny(gpuFootprint))
                {
                    if (ringOps())
                    {
                        postOp(RingOp::Gpu, gpuFootprint, [&](PostedRun &slot) { slot.sprites.swap(gpuRun); });
                        gpuRun.clear();
                        gpuFootprint = {};
                        return;
                    }
                    fence(kFenceGpu);
                }
                else
                    ++m_stats.overlapped;
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
                    std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
''')
rep('''                                    m_lastTransfer = c.transfer;
                                    execute(c); // host -> local: no VRAM access yet
                                }
                                else
                                    runCommand(c, nullptr);
                                break;
                            case Kind::UploadImage:
                            {
                                const Footprint f = uploadFootprint();
''','''                                    m_lastTransfer = c.transfer;
                                    execute(c); // host -> local: no VRAM access yet
                                    m_xferReset.store(false, std::memory_order_relaxed);
                                    m_xfer = Xfer::Fresh;
                                }
                                else
                                {
                                    m_xfer = Xfer::Blocked;
                                    runCommand(c, nullptr);
                                }
                                break;
                            case Kind::VsyncMark:
                            {
                                Footprint f;
                                f.rFull.fill(~uint64_t{0});
                                if (!ringOps() || !snapSlots() || !markPresentEnabled())
                                    runCommand(c, nullptr);
                                // Also when an earlier snapshot is still in the ring: they stay in order.
                                else if (conflictsAny(f) || m_snapEnd > doneRuns())
                                {
                                    postOp(RingOp::Snap, f, [&](PostedRun &slot) { slot.cmd = &c; });
                                    m_snapEnd = m_posted.load(std::memory_order_relaxed);
                                }
                                else
                                    runCommand(c, &f);
                                break;
                            }
                            case Kind::UploadImage:
                            {
                                const Footprint f = uploadFootprint();
                                if (m_xferReset.load(std::memory_order_relaxed))
                                    m_xfer = Xfer::Blocked;
                                if (ringOps() && m_xfer != Xfer::Blocked)
                                {
                                    const bool begin = m_xfer == Xfer::Fresh;
                                    if (m_xfer == Xfer::Deferred || (begin && conflictsAny(f)))
                                    {
                                        m_xfer = Xfer::Deferred;
                                        postOp(RingOp::Upload, f, [&](PostedRun &slot) {
                                            slot.cmd = &c;
                                            slot.begin = begin;
                                            slot.transfer = m_lastTransfer;
                                        });
                                        break;
                                    }
                                    m_xfer = Xfer::Immediate;
                                }
''')
# ---- snapshot without the raster lock ----
rep('''        void takeVsyncSnapshotSlots(const Command &c)
''','''        // rasterLock: false in the ring, where no draw or upload can overlap it.
        void takeVsyncSnapshotSlots(const Command &c, bool takeRasterLock = true)
''')
rep('''                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                copyVram(s.vram''','''                std::unique_lock<std::mutex> rasterLock(m_cpu->RasterMutex(), std::defer_lock);
                if (takeRasterLock)
                    rasterLock.lock();
                copyVram(s.vram''')
# ---- init / reset ----
rep('''            m_inner->Initialize(vram, vramSize);
            std::lock''','''            m_inner->Initialize(vram, vramSize);
            m_uploadCpu.Initialize(vram, vramSize); // claude-gsupload
            m_xferReset.store(true, std::memory_order_relaxed);
            std::lock''')
rep('''            m_inner->Reset();
            publishTransfer();''','''            m_inner->Reset();
            m_uploadCpu.Reset(); // claude-gsupload
            m_xferReset.store(true, std::memory_order_relaxed);
            publishTransfer();''')
# ---- stats ----
rep('''                      << " snap=" << m_snapCount''','''                      << " ring(upload,gpu,snap,barrier)=" << m_opCount[1] << "," << m_opCount[2] << "," << m_opCount[3] << "," << m_opCount[4]
                      << " ms=" << m_opNs[1].exchange(0) / 1000000 << "," << m_opNs[2].exchange(0) / 1000000 << "," << m_opNs[3].exchange(0) / 1000000
                      << " snap=" << m_snapCount''')
rep('''            m_stats = {};
            m_snapCount = 0;''','''            m_stats = {};
            for (uint64_t &v : m_opCount)
                v = 0;
            m_snapCount = 0;''')
# ---- fences: a strip the GS thread took but could not finish goes back to the helpers ----
rep('''                    drawStrip(s, m_stealCache);
                    m_stripBusy[s].store(false, std::memory_order_seq_cst);
''','''                    drawStrip(s, m_stealCache);
                    m_stripBusy[s].store(false, std::memory_order_seq_cst);
                    // Held up by ring work: a helper may have passed this strip over while we had it.
                    if (m_stripDone[s].load(std::memory_order_seq_cst) < m_posted.load(std::memory_order_relaxed))
                        wakeHelpers();
''')
# ---- batch ends: no wait unless the GS thread has nothing else to do ----
rep('''            std::deque<std::deque<Command>> retired;
            uint64_t retiredCommands = 0;
''','''            std::deque<std::deque<Command>> retired;
            uint64_t retiredCommands = 0;
            // claude-gsupload: per retired batch, its commands and the run count it is finished at.
            struct RetiredInfo
            {
                uint64_t commands, end;
            };
            std::deque<RetiredInfo> retiredInfo;
            // Reports and frees the retired batches whose runs are finished.
            const auto reapDone = [&] {
                uint64_t n = 0;
                const uint64_t done = retiredInfo.empty() ? 0u : doneRuns();
                while (!retiredInfo.empty() && retiredInfo.front().end <= done)
                {
                    n += retiredInfo.front().commands;
                    std::deque<Command> b = std::move(retired.front());
                    std::deque<std::deque<Command>> none;
                    reaper.reap(none, b);
                    retired.pop_front();
                    retiredInfo.pop_front();
                }
                if (n == 0u)
                    return;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_completed += n;
                }
                retiredCommands -= n;
                m_doneCv.notify_all();
            };
''')
rep('''                bool more = false;
                if (deferBatchFence() && retired.size() < 8u)
''','''                bool more = false;
                if (ringOps() && deferBatchFence())
                {
                    const uint64_t end = m_posted.load(std::memory_order_relaxed);
                    retired.push_back(std::move(batch));
                    batch = {};
                    retiredInfo.push_back({executed, end});
                    retiredCommands += executed;
                    ++m_stats.deferredBatches;
                    reapDone();
                    const auto t0 = std::chrono::steady_clock::now();
                    if (retired.size() > 16u)
                    {
                        waitDone(retiredInfo.front().end);
                        reapDone();
                    }
                    // Out of commands: wait for the helpers, but go on as soon as more arrive.
                    for (int spin = 0; !retired.empty(); ++spin)
                    {
                        bool queued;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            queued = !m_queue.empty();
                        }
                        if (queued)
                            break;
                        if (spin < 400)
                        {
                            for (int i = 0; i < 64; ++i)
                                _mm_pause();
                            reapDone();
                        }
                        else
                        {
                            waitDone(end);
                            reapDone();
                        }
                    }
                    if (retired.empty())
                    {
                        m_fenced = end;
                        m_q = {};
                        m_qHasKey = false;
                        m_epochs.clear();
                    }
                    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    m_stats.fenceSec[kFenceBatchEnd] += dt;
                    ++m_stats.fenceByReason[kFenceBatchEnd];
                    m_batchEnd = std::chrono::steady_clock::now();
                    m_stats.busySec += std::chrono::duration<double>(m_batchEnd - batchStart).count();
                    maybePrintStats();
                    continue;
                }
                if (deferBatchFence() && retired.size() < 8u)
''')
# ---- palette loads that load nothing (TEX0 of a texture without a palette, or CLD saying no load) ----
rep('''                            case Kind::LoadClut:
                            {
''','''                            case Kind::LoadClut:
                            {
                                if (ringOps() && !clutLoads(c.tex0))
                                    break;
''')
rep('''        Footprint clutFootprint(const Command &c) const
''','''        // claude-gsupload: could GSCpuBackend::LoadClut load anything with this TEX0?
        static bool clutLoads(const GSTex0Reg &t)
        {
            const bool indexed = t.psm == GS_PSM_T8 || t.psm == GS_PSM_T4 || t.psm == GS_PSM_T8H ||
                                 t.psm == GS_PSM_T4HL || t.psm == GS_PSM_T4HH;
            return indexed && t.cld >= 1u && t.cld <= 5u;
        }
        Footprint clutFootprint(const Command &c) const
''')
# ---- palettes kept within a run (GS_CPU_BACKEND.cpp, patch_back.py) ----
rep('''                    cache.Invalidate();
                    try
                    {
                        for (const RunDraw &d : run.draws)
                            if (d.strips & bit)''','''                    cache.Invalidate();
                    ps2x_gsSetDrawRun(r + 1u);
                    try
                    {
                        for (const RunDraw &d : run.draws)
                            if (d.strips & bit)''')
rep('''                    catch (...)
                    {
                    }
                }
                ++r;''','''                    catch (...)
                    {
                    }
                    ps2x_gsSetDrawRun(0u);
                }
                ++r;''')
rep('''namespace ps2x_prof
{
    void registerCurrentThread(''','''void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)

namespace ps2x_prof
{
    void registerCurrentThread(''')
(here/'GS_FRONTEND.cpp').write_text(s,encoding='utf-8')
