# patch_schedlite.py: lighter EE scheduler event handling (claude-schedlite). Writes this folder's
# EeScheduler.cpp from claude-steady's (the source of the linked EeScheduler.obj).
#
# processPendingEvents() runs whenever a checkpoint finds work: an EE timer interrupt, a due deadline
# (vblank start/end, the game's alarms) or a posted event. Each run took the event lock and built a
# std::deque (which allocates a 16-byte container proxy) to swap the posted events out, and
# processDueDeadlines() took the lock, read the host clock and scanned the deadline list even when no
# deadline was due, and moved due deadlines into a fresh std::vector (a heap allocation).
#
# * processDueDeadlines() returns at once when m_nextDeadlineCycle is set and still ahead of the EE
#   cycle. That value is never above the earliest deadline: every addition goes through
#   scheduleEvent() (which recomputes it under the lock), and removals can only raise the earliest
#   deadline. So no deadline can be due, and the old code would have found none.
# * Due deadlines (usually one or two) are moved into an 8-entry array on the stack instead of a
#   vector (a vector when more are due). Same entries, same sort, same processing.
# * postEvent() counts posted events (under the lock, with the push). processPendingEvents() skips the
#   lock, the deque and the swap when nothing was posted since its last swap. A post racing with the
#   check is taken by the next pass, as if it had come just after the swap.
#
# PS2X_SCHED_LITE=0: the old paths. =2: check mode: each skip is verified under the lock (no deadline
# due, no event queued; "[sched-lite] check ...").
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent
s = (work / 'claude-steady' / 'EeScheduler.cpp').read_text(encoding='utf-8')
assert 'claude-schedlite' not in s


def sub(old, new):
    global s
    assert s.count(old) == 1, old[:80]
    s = s.replace(old, new)


sub('''#include <cstdlib>
#include <cmath>
''', '''#include <cstdlib>
#include <cmath>
#include <array>  // claude-schedlite
#include <atomic> // claude-schedlite

namespace
{
    // claude-schedlite: see patch_schedlite.py.
    int schedLiteRead()
    {
        const char *e = std::getenv("PS2X_SCHED_LITE");
        const int m = !e || !e[0] ? 1 : (e[0] == '0' ? 0 : (e[0] == '2' ? 2 : 1));
        std::fprintf(stderr, "[sched-lite] scheduler skips idle event work: %s (PS2X_SCHED_LITE=%d)@@NL@@",
                     m == 0 ? "off" : (m == 2 ? "on, each skip checked" : "on"), m);
        return m;
    }
    const int g_schedLite = schedLiteRead();
    std::atomic<uint64_t> g_eventsPosted{0}; // posted events, counted under the event lock
    uint64_t g_eventsSeen = 0;               // the count at the scheduler's last swap (scheduler thread)
    uint64_t g_liteChecks = 0, g_liteBad = 0;
    void schedLiteCheck(bool ok, const char *what)
    {
        ++g_liteChecks;
        if (!ok && ++g_liteBad <= 20u)
            std::fprintf(stderr, "[sched-lite] check MISMATCH: %s@@NL@@", what);
        if ((g_liteChecks & ((1ull << 20) - 1u)) == 0u)
            std::fprintf(stderr, "[sched-lite] check %llu skips, %llu mismatches@@NL@@",
                         static_cast<unsigned long long>(g_liteChecks), static_cast<unsigned long long>(g_liteBad));
    }
}
''')

sub('''        std::lock_guard lock(m_eventMutex);
        m_events.push_back(event);
        m_checkpointPending.store(true, std::memory_order_release);''', '''        std::lock_guard lock(m_eventMutex);
        m_events.push_back(event);
        g_eventsPosted.fetch_add(1u, std::memory_order_release); // claude-schedlite
        m_checkpointPending.store(true, std::memory_order_release);''')

sub('''    std::deque<EeEvent> pending;
    {
        std::lock_guard lock(m_eventMutex);
        pending.swap(m_events);
    }
    for (const EeEvent &event : pending)
    {
        processEvent(event);
    }
''', '''    // claude-schedlite: nothing posted since the last swap: no lock, no deque.
    bool takeEvents = g_schedLite == 0 || g_eventsPosted.load(std::memory_order_acquire) != g_eventsSeen;
    if (!takeEvents && g_schedLite == 2)
    {
        std::lock_guard lock(m_eventMutex);
        schedLiteCheck(m_events.empty(), "events queued at a skip");
        takeEvents = !m_events.empty();
    }
    if (takeEvents)
    {
        std::deque<EeEvent> pending;
        {
            std::lock_guard lock(m_eventMutex);
            pending.swap(m_events);
            g_eventsSeen = g_eventsPosted.load(std::memory_order_relaxed);
        }
        for (const EeEvent &event : pending)
        {
            processEvent(event);
        }
    }
''')

sub('''void EeScheduler::processDueDeadlines()
{
    for (;;)
    {
        std::vector<ScheduledEvent> due;
''', '''void EeScheduler::processDueDeadlines()
{
    // claude-schedlite: the earliest deadline is still ahead (m_nextDeadlineCycle is never above it).
    if (g_schedLite != 0)
    {
        const uint64_t next = m_nextDeadlineCycle.load(std::memory_order_acquire);
        if (next != 0u && next > m_eeCycle)
        {
            if (g_schedLite == 2)
            {
                std::lock_guard lock(m_eventMutex);
                bool noneDue = true;
                for (const ScheduledEvent &item : m_deadlines)
                    noneDue = noneDue && item.deadlineCycle > m_eeCycle;
                schedLiteCheck(noneDue, "a deadline was due at a skip");
                if (!noneDue)
                    goto slow;
            }
            return;
        }
    }
slow:
    for (;;)
    {
        std::vector<ScheduledEvent> due;
        std::array<ScheduledEvent, 8> dueSmall; // claude-schedlite: usually one or two are due
        ScheduledEvent *dueBegin = nullptr, *dueEnd = nullptr;
''')

sub('''            due.insert(due.end(),
                       std::make_move_iterator(m_deadlines.begin()),
                       std::make_move_iterator(firstFuture));''', '''            const size_t dueCount = static_cast<size_t>(firstFuture - m_deadlines.begin());
            if (g_schedLite != 0 && dueCount <= dueSmall.size()) // claude-schedlite
            {
                std::move(m_deadlines.begin(), firstFuture, dueSmall.begin());
                dueBegin = dueSmall.data();
                dueEnd = dueBegin + dueCount;
            }
            else
            {
                due.insert(due.end(),
                           std::make_move_iterator(m_deadlines.begin()),
                           std::make_move_iterator(firstFuture));
                dueBegin = due.data();
                dueEnd = dueBegin + due.size();
            }''')

sub('''        std::sort(due.begin(), due.end(), [](const ScheduledEvent &left, const ScheduledEvent &right)''',
    '''        std::sort(dueBegin, dueEnd, [](const ScheduledEvent &left, const ScheduledEvent &right)''')
sub('''        if (due.empty())
        {
            return;
        }

        for (ScheduledEvent &scheduled : due)
        {''', '''        if (dueBegin == dueEnd)
        {
            return;
        }

        for (ScheduledEvent *duePtr = dueBegin; duePtr != dueEnd; ++duePtr)
        {
            ScheduledEvent &scheduled = *duePtr;''')
s = s.replace('@@NL@@', chr(92) + 'n')
(here / 'EeScheduler.cpp').write_text(s, encoding='utf-8')
print('wrote', here / 'EeScheduler.cpp')
