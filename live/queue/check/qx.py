"""qx.py <mutation 0..n> <out.inc>: the queue as it stands in GS_FRONTEND_frontq.cpp (Command, CommandDeque, limits, push, drain, BatchReaper), 0 = unchanged"""
import sys
s=open('GS_FRONTEND_frontq.cpp',encoding='utf-8',newline='').read().replace('\r\n','\n')
def cut(a,b):
    assert s.count(a)==1 and s.count(b)==1,(s.count(a),s.count(b),a,b); i=s.index(a); j=s.index(b,i); return s[i:j]
q=cut("        enum class Kind : uint8_t\n","        static bool snapSlots()\n")+cut("        // claude-gsbattle: frees finished command batches off the GS thread.\n","        // claude-swboss. All of this is the GS thread's.\n")
a="        class CommandDeque\n        {\n"; assert q.count(a)==1; q=q.replace(a,a+"        public:\n") # only so that the test can count the free blocks
M=[None,
 ("iterator leaves out a block's last command","if (++at == block->count)","if (++at >= block->count - (block->count > 1u))"),
 ("reused block keeps its old count and link","return ::new (static_cast<void *>(b)) Block;","return b;"),
 ("17 commands in a block of 16","m_last->count == room()","m_last->count > room()"),
 ("clear does not destroy the last command of a block","i < b->count; ++i)\n                            items(b)[i].~Command();","i + 1u < b->count; ++i)\n                            items(b)[i].~Command();"),
 ("push without the lock while waiting is not needed","            m_queue.emplace_back(std::forward<T>(c)...);\n","            lock.unlock();\n            m_queue.emplace_back(std::forward<T>(c)...);\n            lock.lock();\n"),
 ("swap forgets the last block","                std::swap(m_last, o.m_last);\n",""),
 ("move assignment does not free what was there","                    clear();\n                    swap(o);","                    m_first = m_last = nullptr;\n                    m_size = 0u;\n                    swap(o);"),
 ("a free block is handed out but stays in the list","                        f.blocks.pop_back();\n","                        if (f.blocks.size() % 4u)\n                            f.blocks.pop_back();\n"),
 ("wake-up only at the second command","if (m_queue.size() == 1u)","if (m_queue.size() == 2u)"),
 ("new block in front of the last one","(m_last ? m_last->next : m_first) = b;","(m_last && m_size % 64u != 32u ? m_last->next : m_first) = b;"),
 ("blocks past the free list's limit are not freed","for (; kept < n; ++kept)\n                        ::operator delete(some[kept]);","for (; kept < n; ++kept)\n                        ;"),
]
m=int(sys.argv[1])
if m<0: print(len(M)-1); raise SystemExit
if m: n,a,b=M[m]; assert q.count(a)==1,(q.count(a),a); q=q.replace(a,b); print('planted %d: %s'%(m,n))
open(sys.argv[2],'w',encoding='utf-8').write(q)
