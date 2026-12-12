# patch_safety.py: copies, with fixes, of four runtime sources.
#  MemoryCard.cpp  card folders copied to card-backups\<date> at the first card call, once the test card folder is set, if they changed (PS2X_CARD_BACKUP=0 = off);
#                  icon.sys brought back if a save was cut off; rename tried again for half a second;
#                  a failed write reports an error; files flushed to disk when closed
#                  (PS2X_CARD_SAFE=0 = all but the backup off)
#  VU.cpp          sceVu0RotTransPers(N) mode the right way round, sceVu0InnerProduct and
#                  sceVu0Normalize without w, sceVu0CameraMatrix's direction too (PS2X_VU0_OLD=1 = as before)
#  LibC.cpp        (on top of claude-printfix's) fabs and floor on doubles in a0/v0 (PS2X_FABS_OLD=1 = as before)
#  ps2_runtime_fusion.cpp (on top of claude-heaphint's) Esc no longer closes the window; closing it
#                  waits (10 s at most) until 2 s after the last memory card write (PS2X_ESC_QUIT=1 = as before)
# usage: patch_safety.py <path of the runtime's Stubs folder>
from pathlib import Path
import sys

here = Path(__file__).resolve().parent
work = here.parent
stubs = Path(sys.argv[1])


def read(p):
    return Path(p).read_text(encoding='utf-8').replace('\r\n', '\n')


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


# ---- memory card
s = read(stubs / 'MemoryCard.cpp')
s = sub(s, '#include "MemoryCard.h"\n', '''#include "MemoryCard.h"
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <io.h>
#endif

// claude-safety: time (steady clock, ms) of the last call that changes a card; the window waits for it.
std::atomic<long long> g_ps2xMcWriteMs{0};
''')
s = sub(s, '''        void ensureMcRootExists(int32_t port)
''', '''        // ---- claude-safety
        bool envIs(const char *name, char value)
        {
            const char *e = std::getenv(name);
            return e && e[0] == value;
        }

        bool mcSafe()
        {
            static const bool on = !envIs("PS2X_CARD_SAFE", '0');
            return on;
        }

        void noteMcWrite()
        {
            g_ps2xMcWriteMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count(),
                                  std::memory_order_relaxed);
        }

        // Relative name -> contents of every file below root (cards are well under 1 MB).
        std::vector<std::pair<std::string, std::string>> readMcTree(const std::filesystem::path &root)
        {
            std::vector<std::pair<std::string, std::string>> out;
            std::error_code ec;
            if (!std::filesystem::is_directory(root, ec))
                return out;
            for (const auto &e : std::filesystem::recursive_directory_iterator(root))
            {
                if (!e.is_regular_file())
                    continue;
                if (e.file_size() > (16u << 20))
                    throw std::runtime_error("file too large");
                std::ifstream f(e.path(), std::ios::binary);
                std::ostringstream text;
                text << f.rdbuf();
                out.emplace_back(e.path().lexically_relative(root).generic_string(), text.str());
            }
            std::sort(out.begin(), out.end());
            return out;
        }

        // Copies both cards to <folder of the cards>\\..\\card-backups\\<date> unless the newest copy
        // there is the same. Never deletes a copy.
        void backUpCards()
        {
            if (envIs("PS2X_CARD_BACKUP", '0'))
                return;
            try
            {
                const std::filesystem::path card0 = getMcRootPath(0), card1 = getMcRootPath(1);
                const auto files0 = readMcTree(card0), files1 = readMcTree(card1);
                if (files0.empty() && files1.empty())
                    return;
                const std::filesystem::path base = card0.parent_path().parent_path() / "card-backups";
                std::filesystem::create_directories(base);
                std::filesystem::path newest;
                for (const auto &e : std::filesystem::directory_iterator(base))
                {
                    if (e.is_directory() && (newest.empty() || e.path().filename() > newest.filename()))
                        newest = e.path();
                }
                if (!newest.empty() && readMcTree(newest / "mc0") == files0 && readMcTree(newest / "mc1") == files1)
                    return;
                const std::time_t now = std::time(nullptr);
                std::tm tm{};
                char name[32] = "unknown";
                if (localtimeSafeMc(&now, &tm))
                    std::strftime(name, sizeof(name), "%Y%m%d-%H%M%S", &tm);
                const std::filesystem::path target = base / name;
                if (std::filesystem::exists(target))
                    return;
                for (int port = 0; port < 2; ++port)
                {
                    for (const auto &[file, text] : port == 0 ? files0 : files1)
                    {
                        const std::filesystem::path out = target / (port == 0 ? "mc0" : "mc1") / file;
                        std::filesystem::create_directories(out.parent_path());
                        std::ofstream f(out, std::ios::binary);
                        f.write(text.data(), static_cast<std::streamsize>(text.size()));
                    }
                }
                std::cerr << "[MC] cards copied to card-backups\\\\" << name << std::endl;
            }
            catch (const std::exception &e)
            {
                std::cerr << "[MC] card backup failed: " << e.what() << std::endl;
            }
        }

        // The game renames icon.sys to xxxx.xxx while it saves; if the program ends there, the game
        // sees no saves at all. Put the name back.
        void restoreMcIcon(int32_t port)
        {
            try
            {
                const std::filesystem::path root = getMcRootPath(port);
                std::error_code ec;
                if (!std::filesystem::is_directory(root, ec))
                    return;
                for (const auto &e : std::filesystem::directory_iterator(root))
                {
                    if (!e.is_directory())
                        continue;
                    const std::filesystem::path icon = e.path() / "icon.sys", hidden = e.path() / "xxxx.xxx";
                    if (std::filesystem::exists(icon) || !std::filesystem::exists(hidden))
                        continue;
                    std::filesystem::rename(hidden, icon);
                    std::cerr << "[MC] card " << port << ": a save was cut off; icon.sys put back" << std::endl;
                }
            }
            catch (const std::exception &e)
            {
                std::cerr << "[MC] icon.sys: " << e.what() << std::endl;
            }
        }

        // The first time anything asks for a card folder: back up both cards and repair a cut-off save,
        // before the game reads them. Other threads wait; calls from inside it go on.
        void mcFirstUse()
        {
            static std::atomic<int> state{0};
            thread_local bool inside = false;
            if (inside || state.load(std::memory_order_acquire) == 2)
                return;
            if (const char *want = std::getenv("PS2X_VULKAN_MC_ROOT"); want && *want)
            {
                std::error_code ec;
                if (!std::filesystem::equivalent(getMcRootPath(0), std::filesystem::path(want), ec))
                    return; // start-up, before the card folder is set
            }
            int expected = 0;
            if (!state.compare_exchange_strong(expected, 1))
            {
                while (state.load(std::memory_order_acquire) != 2)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return;
            }
            inside = true;
            std::cerr << "[MC] cards in " << getMcRootPath(0).string() << " and " << getMcRootPath(1).string() << std::endl;
            backUpCards();
            if (mcSafe())
            {
                restoreMcIcon(0);
                restoreMcIcon(1);
            }
            inside = false;
            state.store(2, std::memory_order_release);
        }

        void ensureMcRootExists(int32_t port)
''')
# localtimeSafeMc is defined further down; move a declaration up.
s = sub(s, '        // ---- claude-safety\n        bool envIs', '        bool localtimeSafeMc(const std::time_t *value, std::tm *out);\n\n        // ---- claude-safety\n        bool envIs')
s = sub(s, '''        std::filesystem::path getMcRootPath(int32_t port)
        {
''', '''        void mcFirstUse(); // claude-safety
        std::filesystem::path getMcRootPath(int32_t port)
        {
''')
s = sub(s, '''                        std::filesystem::rename(oldHostPath, newHostPath, ec);
''', '''                        noteMcWrite();
                        std::filesystem::rename(oldHostPath, newHostPath, ec);
                        // Another program (virus scanner, search) may hold the file for a moment.
                        for (int i = 0; ec && mcSafe() && i < 10; ++i)
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(50));
                            std::filesystem::rename(oldHostPath, newHostPath, ec);
                        }
                        if (ec)
                            std::cerr << "[MC] rename failed: " << ec.message() << std::endl;
''')
s = sub(s, '''                const size_t bytesWritten = std::fwrite(''', '''                noteMcWrite();
                const size_t bytesWritten = std::fwrite(''')
s = sub(s, '''                    std::fflush(it->second.file);
                }
                else
''', '''                    if (std::fflush(it->second.file) != 0 && mcSafe())
                    {
                        result = kMcResultDeniedPermit;
                        std::clearerr(it->second.file);
                        std::cerr << "[MC] write failed" << std::endl;
                    }
                }
                else
''')
s = sub(s, '''                if (!it->second.file || std::fclose(it->second.file) == 0)
''', '''                noteMcWrite();
#ifdef _WIN32
                if (it->second.file && mcSafe())
                {
                    std::fflush(it->second.file);
                    (void)_commit(_fileno(it->second.file)); // fails harmlessly on a file open for reading
                }
#endif
                if (!it->second.file || std::fclose(it->second.file) == 0)
''')
import re as _re
s, _n = _re.subn(r'(\n    void sceMc\w+\(uint8_t \*rdram, R5900Context \*ctx, PS2Runtime \*runtime\)\n    \{\n)', r'\1        mcFirstUse(); // claude-safety\n', s)
assert _n >= 10, _n
print('sceMc functions:', _n)
(here / 'MemoryCard.cpp').write_text(s, encoding='utf-8')

# ---- VU0 math
s = read(stubs / 'VU.cpp')
s = sub(s, '''        // Applies the matrix to the vertex, perspective-divides''', '''        // ---- claude-safety: checked against the game's own machine code.
        bool vu0Old()
        {
            static const bool old = []
            {
                const char *e = std::getenv("PS2X_VU0_OLD");
                return e && e[0] == '1';
            }();
            return old;
        }

        // VFTOI: truncates, saturates.
        int32_t vuFtoi(float f, float scale)
        {
            const float v = f * scale;
            if (v >= 2147483648.0f)
                return 0x7fffffff;
            if (v < -2147483648.0f)
                return static_cast<int32_t>(0x80000000u);
            if (v != v)
                return std::signbit(v) ? static_cast<int32_t>(0x80000000u) : 0x7fffffff;
            return static_cast<int32_t>(v);
        }

        // sceVu0RotTransPers (0x202F20) and -N (0x202EC8): mode 0 = all four lanes 12.4 fixed point,
        // else z and w plain integers.
        void rotTransPersExact(const float (&m)[16], const float (&v)[4], bool mode, int32_t (&out)[4])
        {
            float t[4];
            for (int i = 0; i < 4; ++i)
                t[i] = (m[i] * v[0]) + (m[4 + i] * v[1]) + (m[8 + i] * v[2]) + (m[12 + i] * v[3]);
            const float q = (t[3] != 0.0f) ? (1.0f / t[3])
                                           : std::copysign(std::numeric_limits<float>::max(), t[3]);
            out[0] = vuFtoi(t[0] * q, 16.0f);
            out[1] = vuFtoi(t[1] * q, 16.0f);
            out[2] = vuFtoi(t[2] * q, mode ? 1.0f : 16.0f);
            out[3] = vuFtoi(t[3], mode ? 1.0f : 16.0f);
        }

        // sceVu0Normalize (0x2024E0): length of xyz only, w comes out 0.
        void normalizeExact(const float (&s)[4], float (&o)[4])
        {
            const float len = std::sqrt((s[0] * s[0]) + (s[1] * s[1]) + (s[2] * s[2]));
            const float q = (len > 0.0f) ? (1.0f / len) : 0.0f;
            for (int i = 0; i < 3; ++i)
                o[i] = s[i] * q;
            o[3] = 0.0f;
        }

        // Applies the matrix to the vertex, perspective-divides''')
s = sub(s, '''            rotTransPersOne(m, v, fullFtoi4, out);
            (void)writeVuVec4i(rdram, dstAddr, out);''', '''            if (vu0Old())
                rotTransPersOne(m, v, fullFtoi4, out);
            else
                rotTransPersExact(m, v, fullFtoi4, out);
            (void)writeVuVec4i(rdram, dstAddr, out);''')
s = sub(s, '''                rotTransPersOne(m, v, fullFtoi4, out);
                (void)writeVuVec4i(rdram, outAddr, out);''', '''                if (vu0Old())
                    rotTransPersOne(m, v, fullFtoi4, out);
                else
                    rotTransPersExact(m, v, fullFtoi4, out);
                (void)writeVuVec4i(rdram, outAddr, out);''')
s = sub(s, '(lhs[2] * rhs[2]) + (lhs[3] * rhs[3]);\n', '(lhs[2] * rhs[2]) + (vu0Old() ? lhs[3] * rhs[3] : 0.0f);\n')
s = sub(s, '''            normalize(rawCross, row0);
            normalize(fwd, row2);
''', '''            if (vu0Old())
            {
                normalize(rawCross, row0);
                normalize(fwd, row2);
            }
            else
            {
                normalizeExact(rawCross, row0);
                normalizeExact(fwd, row2);
            }
''')
at = s.index('    void sceVu0Normalize(')
head, tail = s[:at], s[at:]
tail = tail.replace('''        if (readVuVec4f(rdram, srcAddr, src))
        {
            const float len''', '''        if (!vu0Old())
        {
            if (readVuVec4f(rdram, srcAddr, src))
            {
                normalizeExact(src, out);
                (void)writeVuVec4f(rdram, dstAddr, out);
            }
        }
        else if (readVuVec4f(rdram, srcAddr, src))
        {
            const float len''', 1)
s = head + tail
assert s.count('normalizeExact') == 4
s = s.replace('#include "VU.h"\n', '#include "VU.h"\n#include <limits>\n', 1)
(here / 'VU.cpp').write_text(s, encoding='utf-8')

# ---- fabs, floor
s = read(work / 'claude-printfix' / 'LibC.cpp')
for fn, expr in (('floor', 'std::floor(d)'), ('fabs', 'std::fabs(d)')):
    s = sub(s, f'''    void {fn}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {{
''', f'''    void {fn}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {{
        // claude-safety: the game's {fn} takes and returns a double in a 64-bit register (a0, v0).
        static const bool old = std::getenv("PS2X_FABS_OLD") && std::getenv("PS2X_FABS_OLD")[0] == '1';
        if (!old)
        {{
            const uint64_t bits = GPR_U64(ctx, 4);
            double d;
            std::memcpy(&d, &bits, sizeof(d));
            d = {expr};
            uint64_t out;
            std::memcpy(&out, &d, sizeof(out));
            setReturnU64(ctx, out);
            return;
        }}
''')
(here / 'LibC.cpp').write_text(s, encoding='utf-8')

# ---- window
s = read(work / 'claude-heaphint' / 'ps2_runtime_fusion.cpp')
s = sub(s, 'void ps2x_spu2Mix(int16_t *out, unsigned frames);\n', 'void ps2x_spu2Mix(int16_t *out, unsigned frames);\nextern std::atomic<long long> g_ps2xMcWriteMs; // claude-safety (MemoryCard.cpp)\n')
s = sub(s, '''        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title);
        InitAudioDevice();
''', '''        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title);
        if (!(std::getenv("PS2X_ESC_QUIT") && std::getenv("PS2X_ESC_QUIT")[0] == '1'))
            SetExitKey(KEY_NULL); // claude-safety: Esc is Circle on the pad, it closed the game too
        InitAudioDevice();
''')
s = sub(s, '''        if (WindowShouldClose())
        {
            RUNTIME_LOG(''', '''        // claude-safety: not in the middle of a save.
        static long long closeAskedMs = 0;
        const long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
        if (WindowShouldClose() && closeAskedMs == 0)
            closeAskedMs = nowMs;
        if (closeAskedMs != 0 &&
            (nowMs - g_ps2xMcWriteMs.load(std::memory_order_relaxed) >= 2000 || nowMs - closeAskedMs >= 10000))
        {
            RUNTIME_LOG(''')
(here / 'ps2_runtime_fusion.cpp').write_text(s, encoding='utf-8')
