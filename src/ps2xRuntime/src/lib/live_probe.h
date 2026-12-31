// Live probe for the exit-loop investigation (included by ps2_runtime_fusion.cpp).
//
// While the game runs, the probe re-reads a text file (PS2X_PROBE_FILE) whenever it changes
// (checked once per flip) and logs to PS2X_PROBE_LOG. No restart is needed to change what is
// logged. File format, one rule per line ('#' starts a comment):
//
//   call <target> [from <source>] [after] [max <n>] <items...>
//       Log when the guest calls <target> (optionally only from <source>). "after" logs once
//       the call has returned (v0/v1 are the results). At most <n> lines (default 200) per
//       reload of the file.
//   every <n> [max <m>] <items...>
//       Log every <n> flips (items may only use absolute addresses).
//   now <items...>
//       Log once, as soon as the file is loaded (items may only use absolute addresses).
//   poke32 <addr> <value>     poke8 <addr> <value>     pokef <addr> <float>
//       Write guest memory once, right after the file is loaded.
//
// Items: a register (zero at v0 v1 a0-a3 t0-t9 s0-s7 gp sp fp ra, or f0-f31), or a memory read
// TYPE:BASE[+OFF] with TYPE = w (u32), h (u16), b (u8), f (float), v (3 floats), x16/x32/x64
// (hex dump of that many bytes), s (string). BASE = register, hex address, or [BASE+OFF]
// (one level of pointer). Example:  call 4fc710 a1 s:a1 w:[s4+0x1a8]+8 v:a0+0x2130
// The file is also rechecked every half second of host time, so a game stuck in one frame (or
// with every guest thread asleep, through a watcher thread) still reloads it and runs "now".
#pragma once
#include <cstdio>
#include <cstdarg>
#include <cctype>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <climits>
#include <filesystem>
#include <string>
#include <vector>
#include <sstream>
#include <mutex>
#include <atomic>
#include <chrono>
#include <thread>

namespace live_probe
{
struct Base
{
    int reg = -1;      // GPR index, or -1 for an absolute address
    uint32_t addr = 0; // absolute address (reg == -1)
    uint32_t off = 0;  // offset added before the optional dereference
    bool deref = false;
};
struct Item
{
    std::string type; // "" = register value
    int reg = -1;
    int freg = -1;
    Base base;
    uint32_t off = 0;
    std::string text;
};
struct Rule
{
    enum Kind { Call, Every, Now, Poke32, Poke8, PokeF } kind = Call;
    uint32_t target = 0, source = 0, every = 0;
    bool after = false;
    uint32_t max = 200, count = 0;
    uint32_t addr = 0, value = 0;
    float fvalue = 0.f;
    std::vector<Item> items;
};

inline std::vector<Rule> g_rules;
inline bool g_hasCallRules = false;
inline bool g_pendingPokes = false;
inline FILE *g_log = nullptr;
inline std::filesystem::file_time_type g_stamp{};
inline uint32_t g_lastCheckFrame = ~0u;
inline uint32_t g_lastEveryFrame = ~0u;
inline uint32_t g_targets[64];
inline uint32_t g_targetCount = 0;
inline std::recursive_mutex g_mutex;
inline uint8_t *g_rdram = nullptr;
inline std::atomic<int64_t> g_lastTickMs{0};
inline int64_t g_lastCheckMs = 0;
inline uint32_t g_tickCalls = 0;
inline int64_t hostMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline const char *filePath()
{
    static const char *p = std::getenv("PS2X_PROBE_FILE");
    return (p && *p) ? p : nullptr;
}

inline int gprIndex(const std::string &n)
{
    static const char *names[32] = {"zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2",
                                    "t3",   "t4", "t5", "t6", "t7", "s0", "s1", "s2", "s3", "s4", "s5",
                                    "s6",   "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"};
    for (int i = 0; i < 32; ++i)
        if (n == names[i]) return i;
    if (n == "s8") return 30;
    return -1;
}

inline uint32_t parseNum(const std::string &s)
{
    return static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 16));
}

// "<base>[+off]" where base = reg | hex | [<base>+off]
inline bool parseBase(const std::string &s, Base &b, uint32_t &off)
{
    std::string head = s, tail;
    off = 0;
    if (!s.empty() && s[0] == '[')
    {
        const size_t close = s.find(']');
        if (close == std::string::npos) return false;
        const std::string inner = s.substr(1, close - 1);
        tail = s.substr(close + 1);
        const size_t plus = inner.find('+');
        const std::string r = inner.substr(0, plus);
        b.deref = true;
        b.off = plus == std::string::npos ? 0 : parseNum(inner.substr(plus + 1));
        b.reg = gprIndex(r);
        if (b.reg < 0) b.addr = parseNum(r);
    }
    else
    {
        const size_t plus = s.find('+');
        head = s.substr(0, plus);
        tail = plus == std::string::npos ? "" : s.substr(plus);
        b.reg = gprIndex(head);
        if (b.reg < 0) b.addr = parseNum(head);
    }
    if (!tail.empty())
    {
        if (tail[0] != '+') return false;
        off = parseNum(tail.substr(1));
    }
    return true;
}

inline bool parseItem(const std::string &tok, Item &it)
{
    it.text = tok;
    const size_t colon = tok.find(':');
    if (colon == std::string::npos)
    {
        it.reg = gprIndex(tok);
        if (it.reg >= 0) return true;
        if (tok.size() > 1 && tok[0] == 'f' && std::isdigit(static_cast<unsigned char>(tok[1])))
        {
            it.freg = std::atoi(tok.c_str() + 1);
            return it.freg >= 0 && it.freg < 32;
        }
        return false;
    }
    it.type = tok.substr(0, colon);
    return parseBase(tok.substr(colon + 1), it.base, it.off);
}

inline void logf(const char *fmt, ...)
{
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_log, fmt, ap);
    va_end(ap);
}

inline void load()
{
    const char *path = filePath();
    std::vector<Rule> rules;
    FILE *f = std::fopen(path, "rb");
    if (!f) { g_rules.clear(); g_hasCallRules = false; g_targetCount = 0; return; }
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
    std::istringstream lines(text);
    std::string line;
    int lineNo = 0;
    while (std::getline(lines, line))
    {
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        std::istringstream ws(line);
        std::vector<std::string> t;
        std::string w;
        while (ws >> w) t.push_back(w);
        if (t.empty()) continue;
        Rule r;
        size_t i = 1;
        bool ok = true;
        if (t[0] == "call" && t.size() >= 2)
        {
            r.kind = Rule::Call;
            r.target = parseNum(t[1]);
            i = 2;
        }
        else if (t[0] == "now")
        {
            r.kind = Rule::Now;
            i = 1;
        }
        else if (t[0] == "every" && t.size() >= 2)
        {
            r.kind = Rule::Every;
            r.every = std::max<uint32_t>(1u, static_cast<uint32_t>(std::strtoul(t[1].c_str(), nullptr, 10)));
            i = 2;
        }
        else if ((t[0] == "poke32" || t[0] == "poke8" || t[0] == "pokef") && t.size() == 3)
        {
            r.kind = t[0] == "poke32" ? Rule::Poke32 : t[0] == "poke8" ? Rule::Poke8 : Rule::PokeF;
            r.addr = parseNum(t[1]);
            r.value = parseNum(t[2]);
            r.fvalue = std::strtof(t[2].c_str(), nullptr);
            rules.push_back(r);
            continue;
        }
        else ok = false;
        for (; ok && i < t.size(); ++i)
        {
            if (t[i] == "from" && i + 1 < t.size()) r.source = parseNum(t[++i]);
            else if (t[i] == "after") r.after = true;
            else if (t[i] == "max" && i + 1 < t.size()) r.max = static_cast<uint32_t>(std::strtoul(t[++i].c_str(), nullptr, 10));
            else
            {
                Item it;
                if (!parseItem(t[i], it)) { logf("[probe] line %d: bad item '%s'\n", lineNo, t[i].c_str()); ok = false; }
                else r.items.push_back(it);
            }
        }
        if (!ok) { logf("[probe] line %d ignored\n", lineNo); continue; }
        rules.push_back(r);
    }
    g_rules.swap(rules);
    g_hasCallRules = false;
    g_targetCount = 0;
    g_pendingPokes = false;
    for (const Rule &r : g_rules)
    {
        if (r.kind == Rule::Call)
        {
            g_hasCallRules = true;
            if (g_targetCount < 64) g_targets[g_targetCount++] = r.target;
        }
        if (r.kind == Rule::Poke32 || r.kind == Rule::Poke8 || r.kind == Rule::PokeF) g_pendingPokes = true;
    }
    logf("[probe] loaded %zu rules\n", g_rules.size());
    std::fflush(g_log);
}

inline uint8_t *ram(uint8_t *rdram, uint32_t a) { return rdram + (a & 0x1FFFFFFu); }
inline uint32_t gpr(const R5900Context &ctx, int i) { return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[i])); }

inline uint32_t resolve(uint8_t *rdram, const R5900Context *ctx, const Item &it)
{
    uint32_t a = it.base.reg >= 0 ? (ctx ? gpr(*ctx, it.base.reg) : 0u) : it.base.addr;
    if (it.base.deref)
    {
        uint32_t p;
        std::memcpy(&p, ram(rdram, a + it.base.off), 4);
        a = p;
    }
    return a + it.off;
}

inline void printItems(uint8_t *rdram, const R5900Context *ctx, const Rule &r)
{
    for (const Item &it : r.items)
    {
        if (it.type.empty())
        {
            if (!ctx) continue;
            if (it.reg >= 0) logf(" %s=%08x", it.text.c_str(), gpr(*ctx, it.reg));
            else logf(" %s=%g", it.text.c_str(), ctx->f[it.freg]);
            continue;
        }
        const uint32_t a = resolve(rdram, ctx, it);
        if (a == 0u && it.base.deref) { logf(" %s=(null)", it.text.c_str()); continue; }
        uint8_t *p = ram(rdram, a);
        if (it.type == "w") { uint32_t v; std::memcpy(&v, p, 4); logf(" %s=%08x", it.text.c_str(), v); }
        else if (it.type == "h") { uint16_t v; std::memcpy(&v, p, 2); logf(" %s=%04x", it.text.c_str(), v); }
        else if (it.type == "b") logf(" %s=%02x", it.text.c_str(), *p);
        else if (it.type == "f") { float v; std::memcpy(&v, p, 4); logf(" %s=%g", it.text.c_str(), v); }
        else if (it.type == "v")
        {
            float v[3];
            std::memcpy(v, p, 12);
            logf(" %s=(%.3f %.3f %.3f)", it.text.c_str(), v[0], v[1], v[2]);
        }
        else if (it.type == "s")
        {
            char s[64];
            size_t k = 0;
            for (; k < sizeof(s) - 1 && p[k] >= 0x20 && p[k] < 0x7f; ++k) s[k] = static_cast<char>(p[k]);
            s[k] = 0;
            logf(" %s=\"%s\"", it.text.c_str(), s);
        }
        else if (it.type == "x16" || it.type == "x32" || it.type == "x64")
        {
            const int len = std::atoi(it.type.c_str() + 1);
            logf(" %s=", it.text.c_str());
            for (int k = 0; k < len; k += 4)
            {
                uint32_t v;
                std::memcpy(&v, p + k, 4);
                logf("%s%08x", k ? "." : "", v);
            }
        }
    }
}

inline void printNow(uint8_t *rdram, uint32_t frame, const char *who)
{
    for (Rule &r : g_rules)
    {
        if (r.kind != Rule::Now) continue;
        logf("[now] f=%u%s", frame, who);
        printItems(rdram, nullptr, r);
        logf("\n");
    }
    std::fflush(g_log);
}

inline void check(uint8_t *rdram, uint32_t frame, bool newFrame, const char *who);

inline void watcher()
{
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (hostMs() - g_lastTickMs.load(std::memory_order_relaxed) < 1000) continue;
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        check(g_rdram, g_lastCheckFrame, false, " (watcher: no guest dispatch for 1 s)");
    }
}

// Called once per dispatch: reloads the file at most once per flip or half second of host time,
// applies pokes and runs "every" rules.
inline void tick(uint8_t *rdram, uint32_t frame)
{
    if (!filePath()) return;
    const bool newFrame = frame != g_lastCheckFrame;
    if (!newFrame && (++g_tickCalls & 0xFFFu) != 0u) return;
    const int64_t now = hostMs();
    g_lastTickMs.store(now, std::memory_order_relaxed);
    if (!newFrame && now - g_lastCheckMs < 500) return;
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    if (!g_rdram && rdram)
    {
        g_rdram = rdram;
        std::thread(watcher).detach();
    }
    check(rdram, frame, newFrame, "");
}

inline void check(uint8_t *rdram, uint32_t frame, bool newFrame, const char *who)
{
    g_lastCheckMs = hostMs();
    g_lastCheckFrame = frame;
    if (!g_log)
    {
        const char *lp = std::getenv("PS2X_PROBE_LOG");
        g_log = std::fopen(lp && *lp ? lp : "probe.log", "w");
    }
    // claude-gtlite: read probe.txt's timestamp at most every PS2X_PROBE_STAT_MS (default 250) ms.
    static const int64_t statMs = []
    {
        const char *v = std::getenv("PS2X_PROBE_STAT_MS");
        return static_cast<int64_t>(v && *v ? std::atoll(v) : 250);
    }();
    static int64_t lastStatMs = INT64_MIN / 2;
    bool loaded = false;
    if (statMs <= 0 || g_lastCheckMs - lastStatMs >= statMs)
    {
        lastStatMs = g_lastCheckMs;
        std::error_code ec;
        const auto stamp = std::filesystem::last_write_time(filePath(), ec);
        if (!ec && stamp != g_stamp)
        {
            g_stamp = stamp;
            load();
            loaded = true;
        }
    }
    if (!rdram) return;
    if (loaded) printNow(rdram, frame, who);
    if (!newFrame && !g_pendingPokes) return;
    if (g_pendingPokes)
    {
        g_pendingPokes = false;
        for (const Rule &r : g_rules)
        {
            if (r.kind == Rule::Poke32) std::memcpy(ram(rdram, r.addr), &r.value, 4);
            else if (r.kind == Rule::Poke8) *ram(rdram, r.addr) = static_cast<uint8_t>(r.value);
            else if (r.kind == Rule::PokeF) std::memcpy(ram(rdram, r.addr), &r.fvalue, 4);
            else continue;
            logf("[probe] f=%u poke %08x\n", frame, r.addr);
        }
    }
    bool wrote = false;
    for (Rule &r : g_rules)
    {
        if (!newFrame || r.kind != Rule::Every || frame % r.every != 0 || r.count >= r.max) continue;
        ++r.count;
        logf("[every] f=%u", frame);
        printItems(rdram, nullptr, r);
        logf("\n");
        wrote = true;
    }
    if (wrote || (frame % 30u) == 0) std::fflush(g_log);
}

inline bool watched(uint32_t target)
{
    if (!g_hasCallRules) return false;
    for (uint32_t i = 0; i < g_targetCount; ++i)
        if (g_targets[i] == target) return true;
    return false;
}

inline void onCall(uint8_t *rdram, const R5900Context &ctx, uint32_t target, uint32_t source, uint32_t frame,
                   bool after)
{
    for (Rule &r : g_rules)
    {
        if (r.kind != Rule::Call || r.target != target || r.after != after) continue;
        if (r.source && r.source != source) continue;
        if (r.count >= r.max) continue;
        ++r.count;
        logf("[%s] f=%u %08x<%08x", after ? "ret" : "call", frame, target, source);
        printItems(rdram, &ctx, r);
        logf("\n");
    }
}
} // namespace live_probe
