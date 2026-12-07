# Writes GS_FRONTEND.cpp: claude-vsyncsnap's GS frontend, but the GS thread no longer frees the
# command batches it has finished.
#
# Battle profile (perf-checkpoint.prof, dsrumble build): the chain is VU1 worker -> gsfront -> GS
# backend queue, and the GS thread is the limit (almost never idle). About 7% of its time went to
# destroying finished batches (std::deque<Command>: every command's vertex and upload vectors freed
# one by one) after the batch-end fence. Those batches are now handed to a "reaper" thread that frees
# them; nothing reads them any more (the fence just waited for the helpers). Same drawing, same order.
# PS2X_GS_REAP=0 frees them on the GS thread as before.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-vsyncsnap' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''        void workerLoopAsync()
        {
            startAsyncHelpers();
''',
    '''        // claude-gsbattle: frees finished command batches off the GS thread.
        static bool reapEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_REAP");
                const bool enabled = !(v && v[0] == '0');
                std::cerr << "[gs-reap] finished batches freed on " << (enabled ? "a separate thread" : "the GS thread (PS2X_GS_REAP=0)") << std::endl;
                return enabled;
            }();
            return on;
        }

        class BatchReaper
        {
        public:
            BatchReaper()
            {
                if (reapEnabled())
                    m_thread = std::thread([this] { loop(); });
            }
            ~BatchReaper()
            {
                if (m_thread.joinable())
                {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_stop = true;
                    }
                    m_cv.notify_one();
                    m_thread.join();
                }
            }
            // Takes the batches (leaves them empty); frees them here when reaping is off.
            void reap(std::deque<std::deque<Command>> &retired, std::deque<Command> &batch)
            {
                if (!m_thread.joinable())
                {
                    retired.clear();
                    batch.clear();
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    for (std::deque<Command> &b : retired)
                        m_garbage.push_back(std::move(b));
                    m_garbage.push_back(std::move(batch));
                }
                retired.clear();
                batch = {};
                m_cv.notify_one();
            }

        private:
            void loop()
            {
                ps2x_prof::registerCurrentThread("gsreap");
                std::vector<std::deque<Command>> work;
                std::unique_lock<std::mutex> lock(m_mutex);
                for (;;)
                {
                    m_cv.wait(lock, [this] { return m_stop || !m_garbage.empty(); });
                    if (m_garbage.empty() && m_stop)
                        return;
                    work.swap(m_garbage);
                    lock.unlock();
                    work.clear(); // the frees
                    lock.lock();
                }
            }

            std::mutex m_mutex;
            std::condition_variable m_cv;
            std::vector<std::deque<Command>> m_garbage;
            bool m_stop = false;
            std::thread m_thread;
        };

        void workerLoopAsync()
        {
            startAsyncHelpers();
            BatchReaper reaper;
''')

sub('''                    fence(kFenceBatchEnd); // the runs point into 'batch' and the retired batches
                    retired.clear();
                    batch.clear();
''',
    '''                    fence(kFenceBatchEnd); // the runs point into 'batch' and the retired batches
                    reaper.reap(retired, batch);
''')

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote GS_FRONTEND.cpp')
