"""patch_upload.py <in> <out>: LateUploadPool (latepool.inc): a large upload returns when all rows are written, not when all threads have reported. PS2X_GS_UPLOAD_LATE=0 = as before; UploadImage itself stays as it is (compiler profile)"""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; s=Path(sys.argv[1]).read_bytes().decode('utf-8'); crlf='\r\n' in s; s=s.replace('\r\n','\n')
def rep(a,b):
    global s
    assert s.count(a)==1,a; s=s.replace(a,b)
rep("    class UploadPool\n    {\n",(h/'latepool.inc').read_text()+"    class UploadPool\n    {\n")
rep("        unsigned threads() const { return m_threads; }\n        // Runs fn(row)","        unsigned threads() const { return g_uploadLate ? LateUploadPool::get().threads() : m_threads; }\n        // Runs fn(row)")
rep("            std::function<void(uint32_t)> job = std::forward<Fn>(fn);\n","""            if (g_uploadLate)
            {
                using F = std::remove_reference_t<Fn>;
                LateUploadPool::get().run(rows, [](const void *f, uint32_t r) { (*static_cast<const F *>(f))(r); }, std::addressof(fn));
                return;
            }
            std::function<void(uint32_t)> job = std::forward<Fn>(fn);
""")
rep("            const unsigned hw = std::max(2u, std::thread::hardware_concurrency());\n            m_threads = std::min(7u, hw - 1u);\n            for (unsigned i = 0; i < m_threads; ++i)\n                std::thread([this] { loop(); }).detach();\n        }\n        void work(","            if (g_uploadLate)\n                return; // LateUploadPool has the threads\n            const unsigned hw = std::max(2u, std::thread::hardware_concurrency());\n            m_threads = std::min(7u, hw - 1u);\n            for (unsigned i = 0; i < m_threads; ++i)\n                std::thread([this] { loop(); }).detach();\n        }\n        void work(")
Path(sys.argv[2]).write_bytes((s.replace('\n','\r\n') if crlf else s).encode('utf-8')); print('patched')
