"""Cuts one part out of the drawing code, so that a small program can test it alone (used by stress.py; nothing to run here).

pool(text)       gs_cpu_backend.cpp -> the class LateUploadPool
queue(text, n)   gs_frontend.cpp -> the command queue; n > 0 plants mistake n of MISTAKES, to see that the test finds it"""
import common as c

MISTAKES = [
    ("iterator leaves out a block's last command", 'if (++at == block->count)', 'if (++at >= block->count - (block->count > 1u))'),
    ('reused block keeps its old count and link', 'return ::new (static_cast<void *>(b)) Block;', 'return b;'),
    ('17 commands in a block of 16', 'm_last->count == room()', 'm_last->count > room()'),
    ('clear does not destroy the last command of a block', 'i < b->count; ++i)\n                            items(b)[i].~Command();', 'i + 1u < b->count; ++i)\n                            items(b)[i].~Command();'),
    ('push gives the lock away in the middle', '            m_queue.emplace_back(std::forward<T>(c)...);\n', '            lock.unlock();\n            m_queue.emplace_back(std::forward<T>(c)...);\n            lock.lock();\n'),
    ('swap forgets the last block', '                std::swap(m_last, o.m_last);\n', ''),
    ('move assignment does not free what was there', '                    clear();\n                    swap(o);', '                    m_first = m_last = nullptr;\n                    m_size = 0u;\n                    swap(o);'),
    ('a free block is handed out but stays in the list', '                        f.blocks.pop_back();\n', '                        if (f.blocks.size() % 4u)\n                            f.blocks.pop_back();\n'),
    ('wake-up only at the second command', 'if (m_queue.size() == 1u)', 'if (m_queue.size() == 2u)'),
    ('new block in front of the last one', '(m_last ? m_last->next : m_first) = b;', '(m_last && m_size % 64u != 32u ? m_last->next : m_first) = b;'),
    ("blocks past the free list's limit are not freed", 'for (; kept < n; ++kept)\n                        ::operator delete(some[kept]);', 'for (; kept < n; ++kept)\n                        ;'),
]


def part(text, first, after, more=''):
    """The text from first up to after; with more = after: up to its end."""
    if text.count(first) != 1 or after not in text[text.index(first):]:
        raise c.Stop(f'The source has changed; cut.py looks for: {first.strip()}')
    i = text.index(first)
    return text[i:text.index(after, i)] + more


END = '            std::thread m_thread;\n        };\n'


def pool(text):
    return part(text, '    class LateUploadPool\n', '    static const bool g_uploadLate')


def queue(text, mistake=0):
    q = (part(text, '        enum class Kind : uint8_t\n', '        static bool snapSlots()\n') +
         part(text, '        static bool reapEnabled()\n', END, END))
    swaps = [('', '        class CommandDeque\n        {\n', '        class CommandDeque\n        {\n        public:\n')]  # so that the test can count the free blocks
    if mistake:
        swaps.append(MISTAKES[mistake - 1])
    for _, a, b in swaps:
        if q.count(a) != 1:
            raise c.Stop(f'The source has changed; cut.py looks for: {a.strip()}')
        q = q.replace(a, b)
    return q
