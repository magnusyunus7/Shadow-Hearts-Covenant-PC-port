// aot_gen: translate VU1 microprograms into C++ (see vu1_aot_rt.h).
//
// usage: aot_gen.exe <out.cpp> <input>...
//   input: a VUC1 capture (PS2X_VU1_SAMPLE_DUMP / PS2X_VU1_COLLAPSE_DUMP) or an
//          AOT1 program dump (PS2X_VU1_AOT_DUMP, fuzz FUZZ_EMIT).
//
// The generator walks each program from its entry with an abstract copy of
// the interpreter's pipeline (relative ready cycles of every queued write,
// flag entry, Q, P, store), using the interpreter's own decoder for the
// operand usage and latencies. Each distinct (pc, pipeline state) becomes one
// labelled block of straight C++; equal states merge, so loops close.
#include "gen_open.h"
#include "runtime/ps2_vu1.h"
#include "ps2_vu1_detail.h"
#include "vu1_aot_rt.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using Pair = VU1Interpreter::DecodedInstructionPair;
using Usage = VU1Interpreter::InstructionUsage;

#include "ps2_runtime.h"
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

namespace
{
    constexpr uint32_t kCodeSize = 0x4000u;
    constexpr uint32_t kPcMask = 0x3FFFu;
    constexpr size_t kMaxNodes = 12000;

    struct PVf { uint8_t reg, live, rel, slot; };
    struct PVi { uint8_t reg, rel, slot; };
    struct PAcc { uint8_t live, rel, slot; };
    struct PFlag { uint8_t valid, rel, wm, ws, wst, wc; };
    struct PSl { uint8_t valid, rel; };

    struct St
    {
        uint32_t pc = 0;
        uint32_t brTarget = 0;
        uint8_t brPending = 0, brDelay = 0, brDyn = 0;
        uint8_t ebit = 0;
        uint8_t drain = 0;
        uint8_t bkValid = 0, bkReg = 0;
        std::vector<PVf> vf;
        std::vector<PVi> vi;
        std::vector<PAcc> acc;
        PFlag fl[8]{};
        PSl fdiv{};
        PSl efu[2]{};
        uint8_t efuRes = 0;
        PSl stq[8]{};

        std::string key() const
        {
            std::string k;
            auto put = [&](const void *p, size_t n) { k.append(static_cast<const char *>(p), n); };
            put(&pc, 4); put(&brTarget, 4);
            const uint8_t b[] = {brPending, brDelay, brDyn, ebit, drain, bkValid, bkReg, efuRes,
                                 static_cast<uint8_t>(vf.size()), static_cast<uint8_t>(vi.size()),
                                 static_cast<uint8_t>(acc.size())};
            put(b, sizeof(b));
            for (const auto &e : vf) put(&e, sizeof(e));
            for (const auto &e : vi) put(&e, sizeof(e));
            for (const auto &e : acc) put(&e, sizeof(e));
            put(fl, sizeof(fl)); put(&fdiv, sizeof(fdiv)); put(efu, sizeof(efu)); put(stq, sizeof(stq));
            return k;
        }

        int maxRel() const
        {
            int m = drain;
            for (const auto &e : vf) m = std::max<int>(m, e.rel);
            for (const auto &e : vi) m = std::max<int>(m, e.rel);
            for (const auto &e : acc) m = std::max<int>(m, e.rel);
            for (const auto &e : fl) if (e.valid) m = std::max<int>(m, e.rel);
            if (fdiv.valid) m = std::max<int>(m, fdiv.rel);
            for (const auto &e : efu) if (e.valid) m = std::max<int>(m, e.rel);
            for (const auto &e : stq) if (e.valid) m = std::max<int>(m, e.rel);
            return m;
        }
    };

    std::string hex(uint32_t v)
    {
        char b[16];
        std::snprintf(b, sizeof(b), "0x%Xu", v);
        return b;
    }

    struct Out
    {
        std::string s;
        Out &operator<<(const std::string &v) { s += v; return *this; }
        Out &operator<<(const char *v) { s += v; return *this; }
        Out &operator<<(int v) { s += std::to_string(v); return *this; }
        Out &operator<<(unsigned v) { s += std::to_string(v); return *this; }
        Out &operator<<(uint64_t v) { s += std::to_string(v); return *this; }
    };

    // Commit everything due within the next k cycles (relative to the cycle in
    // c.cycle at this point of the code), in the interpreter's per-cycle order.
    void shift(St &s, int k, Out &o)
    {
        for (int t = 1; t <= k; ++t)
        {
            const std::string at = "c.cycle + " + std::to_string(t) + "u";
            for (int j = 0; j < 8; ++j)
            {
                const PFlag &f = s.fl[j];
                if (!f.valid || f.rel != t)
                    continue;
                if (f.wm) o << "  c.st->mac = c.flMac[" << j << "];\n";
                if (f.ws) o << "  vu1aot::commitStatus(c, " << j << ");\n";
                if (f.wst) o << "  vu1aot::commitSticky(c, " << j << ");\n";
                if (f.wc) o << "  c.st->clip = c.flClip[" << j << "];\n";
            }
            if (s.fdiv.valid && s.fdiv.rel == t)
                o << "  vu1aot::commitQ(c);\n";
            for (int j = 0; j < 2; ++j)
                if (s.efu[j].valid && s.efu[j].rel == t)
                    o << "  c.st->p = c.efuVal[" << j << "];\n";
            for (int j = 0; j < 8; ++j)
                if (s.stq[j].valid && s.stq[j].rel == t)
                    o << "  vu1aot::commitStore(c, " << j << ", " << at << ");\n";
            std::vector<PVf> vfs = s.vf;
            std::sort(vfs.begin(), vfs.end(), [](const PVf &a, const PVf &b) { return a.slot < b.slot; });
            for (const auto &e : vfs)
                if (e.rel == t && e.live)
                    o << "  vu1aot::blend(c.st->vf[" << e.reg << "], c.vfv[" << e.slot << "], " << e.live << ");\n";
            for (const auto &e : s.vi)
                if (e.rel == t)
                    o << "  c.st->vi[" << e.reg << "] = static_cast<int16_t>(c.viv[" << e.slot << "]);\n";
            for (const auto &e : s.acc)
                if (e.rel == t && e.live)
                    o << "  vu1aot::blend(c.st->acc, c.accv[" << e.slot << "], " << e.live << ");\n";
        }
        auto dec = [k](uint8_t &r) { r = r > k ? static_cast<uint8_t>(r - k) : 0u; };
        std::vector<PVf> vf;
        for (auto e : s.vf) { if (e.rel > k) { dec(e.rel); vf.push_back(e); } }
        s.vf = vf;
        std::vector<PVi> vi;
        for (auto e : s.vi) { if (e.rel > k) { dec(e.rel); vi.push_back(e); } }
        s.vi = vi;
        std::vector<PAcc> acc;
        for (auto e : s.acc) { if (e.rel > k) { dec(e.rel); acc.push_back(e); } }
        s.acc = acc;
        for (auto &f : s.fl) { if (f.valid) { if (f.rel <= k) f = {}; else dec(f.rel); } }
        if (s.fdiv.valid) { if (s.fdiv.rel <= k) s.fdiv = {}; else dec(s.fdiv.rel); }
        for (auto &e : s.efu) { if (e.valid) { if (e.rel <= k) e = {}; else dec(e.rel); } }
        for (auto &e : s.stq) { if (e.valid) { if (e.rel <= k) e = {}; else dec(e.rel); } }
        dec(s.drain);
        dec(s.efuRes);
    }

    std::string handoffInit(const St &s, bool dynPc)
    {
        std::ostringstream h;
        h << "{" << (dynPc ? 0xFFFFFFFFu : s.pc) << "u, " << s.brTarget << "u, " << int(s.brPending) << ", "
          << int(s.brDelay) << ", " << int(s.brDyn) << ", " << int(s.ebit) << ", " << int(s.drain) << ", "
          << s.vf.size() << ", " << s.vi.size() << ", " << s.acc.size() << ", ";
        int nFlag = 0, nStore = 0, nEfu = 0;
        for (const auto &f : s.fl) nFlag += f.valid;
        for (const auto &e : s.stq) nStore += e.valid;
        for (const auto &e : s.efu) nEfu += e.valid;
        h << nFlag << ", " << nStore << ", " << nEfu << ", " << int(s.fdiv.valid) << ", " << int(s.fdiv.rel) << ", "
          << int(s.efuRes) << ", " << int(s.bkValid) << ", " << int(s.bkReg) << ", {";
        for (const auto &e : s.vf) h << "{" << int(e.reg) << "," << int(e.live) << "," << int(e.rel) << "," << int(e.slot) << "},";
        h << "}, {";
        for (const auto &e : s.vi) h << "{" << int(e.reg) << "," << int(e.rel) << "," << int(e.slot) << "},";
        h << "}, {";
        for (const auto &e : s.acc) h << "{" << int(e.live) << "," << int(e.rel) << "," << int(e.slot) << "},";
        h << "}, {";
        for (int j = 0; j < 8; ++j)
            if (s.fl[j].valid)
                h << "{" << j << "," << int(s.fl[j].rel) << "," << int(s.fl[j].wm) << "," << int(s.fl[j].ws) << ","
                  << int(s.fl[j].wst) << "," << int(s.fl[j].wc) << "},";
        h << "}, {";
        for (int j = 0; j < 8; ++j)
            if (s.stq[j].valid)
                h << "{" << j << "," << int(s.stq[j].rel) << "},";
        h << "}, {";
        for (int j = 0; j < 2; ++j)
            if (s.efu[j].valid)
                h << "{" << j << "," << int(s.efu[j].rel) << "},";
        h << "}}";
        return h.str();
    }

    uint8_t laneBit(uint32_t component) { return static_cast<uint8_t>(1u << (3u - component)); }

    struct Translator
    {
        const uint8_t *code;
        VU1Interpreter &vu;
        uint32_t entry;
        std::string name;
        std::unordered_map<std::string, int> ids;
        std::deque<St> work;
        std::vector<St> states;
        Out body;
        // Each program is split into chunks of kChunk blocks: gotos inside a chunk, and a small
        // dispatch loop between chunks (keeps the compiler's work linear in program size).
        // Blocks are placed in depth-first order of the control flow (first successor first),
        // so most jumps stay inside their chunk.
        static constexpr int kChunk = 48;
        int curNode = 0;
        std::vector<Out> nodeCode;
        struct NodeInfo
        {
            int stall = 0;
            bool kick = false;        // XGKICK: waits a run-time number of cycles
            bool limitChange = false; // commits a store or starts XGKICK: c.limit may drop
            std::string handoff;      // hand back at this node, before its stall
        };
        std::vector<NodeInfo> info;
        static constexpr int kMaxSpan = 64; // cycles one check may cover
        int checkPoints = 0;
        // Which nodes keep a budget check, and how many cycles each check covers.
        std::vector<int> budgetChecks(int n)
        {
            info.resize(n);
            std::vector<char> cp(n, 0);
            cp[0] = 1;
            for (int v = 0; v < n; ++v)
            {
                if (info[v].kick)
                    cp[v] = 1;
                if (info[v].kick || info[v].limitChange)
                    for (int t : succ[v]) cp[t] = 1;
            }
            // Every loop gets a check point: targets of DFS back edges.
            {
                std::vector<char> color(n, 0);
                std::vector<std::pair<int, size_t>> st;
                for (int root = 0; root < n; ++root)
                {
                    if (color[root]) continue;
                    st.push_back({root, 0});
                    color[root] = 1;
                    while (!st.empty())
                    {
                        auto &[v, i] = st.back();
                        if (i < succ[v].size())
                        {
                            const int t = succ[v][i++];
                            if (color[t] == 1) cp[t] = 1;
                            else if (color[t] == 0) { color[t] = 1; st.push_back({t, 0}); }
                        }
                        else { color[v] = 2; st.pop_back(); }
                    }
                }
            }
            // Bound per check point: max over the nodes it covers of (cycles before them + their stall).
            // A node more than kMaxSpan cycles in becomes a check point itself; repeat until stable.
            std::vector<int> bound(n, -1);
            for (bool changed = true; changed;)
            {
                changed = false;
                for (int v = 0; v < n; ++v)
                {
                    if (!cp[v]) continue;
                    // Longest path over non-check nodes (acyclic: every loop has a check point).
                    std::vector<int> best(n, -1);
                    std::vector<int> order;
                    std::vector<int> stack{v};
                    best[v] = 0;
                    int b = info[v].stall;
                    // Simple relaxation (segments are small).
                    std::deque<int> q{v};
                    while (!q.empty())
                    {
                        const int u = q.front(); q.pop_front();
                        if (info[u].kick && u != v) continue;
                        if (info[u].kick) continue; // successors of a kick are check points
                        const int d = best[u] + info[u].stall + 1;
                        for (int t : succ[u])
                        {
                            if (cp[t]) continue;
                            if (d > best[t])
                            {
                                best[t] = d;
                                q.push_back(t);
                            }
                        }
                    }
                    for (int t = 0; t < n; ++t)
                    {
                        if (best[t] < 0 || t == v) continue;
                        if (best[t] > kMaxSpan) { cp[t] = 1; changed = true; }
                        b = std::max(b, best[t] + info[t].stall);
                    }
                    bound[v] = b;
                }
            }
            for (int v = 0; v < n; ++v)
            {
                if (cp[v]) ++checkPoints;
                else bound[v] = -1;
            }
            return bound;
        }
        std::vector<std::vector<int>> succ;
        std::string jumpTo(int t)
        {
            if (static_cast<int>(succ.size()) <= curNode)
                succ.resize(curNode + 1);
            succ[curNode].push_back(t);
            // Resolved by assemble() once every block has its chunk.
            return std::string("\x01") + std::to_string(t) + "\x01";
        }
        void assemble()
        {
            const int n = static_cast<int>(nodeCode.size());
            succ.resize(n);
            std::vector<int> order, chunkOf(n, -1);
            std::vector<char> seen(n, 0);
            std::vector<int> stack;
            for (int root = 0; root < n; ++root)
            {
                if (seen[root])
                    continue;
                stack.push_back(root);
                while (!stack.empty())
                {
                    const int v = stack.back();
                    stack.pop_back();
                    if (seen[v])
                        continue;
                    seen[v] = 1;
                    order.push_back(v);
                    for (auto it = succ[v].rbegin(); it != succ[v].rend(); ++it)
                        if (!seen[*it])
                            stack.push_back(*it);
                }
            }
            for (int i = 0; i < n; ++i)
                chunkOf[order[i]] = i / kChunk;
            const int chunks = (n + kChunk - 1) / kChunk;
            const std::vector<int> bound = budgetChecks(n);
            auto resolve = [&](const std::string &code, int from)
            {
                std::string r;
                r.reserve(code.size());
                for (size_t i = 0; i < code.size(); ++i)
                {
                    if (code[i] == '\x02')
                    {
                        const size_t end = code.find('\x02', i + 1);
                        const int t = std::stoi(code.substr(i + 1, end - i - 1));
                        if (bound[t] >= 0 && !info[t].handoff.empty())
                            r += "  if (c.cycle + " + std::to_string(bound[t]) + "u >= c.limit) " + info[t].handoff + "\n";
                        i = end;
                        continue;
                    }
                    if (code[i] != '\x01')
                    {
                        r += code[i];
                        continue;
                    }
                    const size_t end = code.find('\x01', i + 1);
                    const int t = std::stoi(code.substr(i + 1, end - i - 1));
                    if (chunkOf[t] == chunkOf[from])
                        r += "goto N" + std::to_string(t) + ";";
                    else
                        r += "return " + std::to_string(t + 2) + ";";
                    i = end;
                }
                return r;
            };
            for (int k = 0; k < chunks; ++k)
            {
                const int first = k * kChunk, last = std::min(n, (k + 1) * kChunk);
                body << "static int " << name << "C" << k << "(vu1aot::Ctx &c, int n)\n{\n  uint64_t cyc = c.cycle;\n  switch (n)\n  {\n";
                for (int i = first; i < last; ++i)
                    body << "  case " << order[i] << ": goto N" << order[i] << ";\n";
                body << "  default: __assume(0);\n  }\n";
                // Stage 2 (claude-vu1v2): the cycle counter lives in a local for the whole chunk,
                // so the per-pair update and the budget check need no memory round trip. Only
                // kickStart reads Ctx::cycle and nothing but this code writes it during a run,
                // so it is written back before kickStart and before every return.
                std::string chunk;
                for (int i = first; i < last; ++i)
                    chunk += resolve(nodeCode[order[i]].s, order[i]);
                auto replaceAll = [](std::string &t, const std::string &a, const std::string &b)
                {
                    for (size_t at = t.find(a); at != std::string::npos; at = t.find(a, at + b.size()))
                        t.replace(at, a.size(), b);
                };
                replaceAll(chunk, "c.cycle", "cyc");
                replaceAll(chunk, "c.kickStart(c,", "c.cycle = cyc; c.kickStart(c,");
                replaceAll(chunk, "return ", "c.cycle = cyc; return ");
                body << chunk;
                body << "}\n\n";
            }
            body << "static int (*const " << name << "T[])(vu1aot::Ctx &, int) = {";
            for (int k = 0; k < chunks; ++k)
                body << (k ? ", " : "") << name << "C" << k;
            body << "};\n";
            body << "static const uint16_t " << name << "K[] = {";
            for (int i = 0; i < n; ++i)
                body << (i ? "," : "") << chunkOf[i];
            body << "};\n\n";
            body << "int " << name << "(vu1aot::Ctx &c)\n{\n  int n = 0;\n  for (;;)\n  {\n"
                 << "    const int rc = " << name << "T[" << name << "K[n]](c, n);\n"
                 << "    if (rc < 2)\n      return rc;\n    n = rc - 2;\n  }\n}\n\n";
        }
        Out handoffs;
        int handoffCount = 0;
        std::set<uint32_t> covered;
        std::vector<uint32_t> jrTargets;
        bool failed = false;
        std::string failReason;
        // statistics
        int handoffNodes = 0;

        Translator(const uint8_t *c, VU1Interpreter &v, uint32_t e, std::string n, const std::vector<uint32_t> &extraJr)
            : code(c), vu(v), entry(e), name(std::move(n))
        {
            for (uint32_t t : extraJr)
                jrTargets.push_back(t & kPcMask);
            for (uint32_t pc = 0; pc < kCodeSize; pc += 8)
            {
                const Pair p = vu.decodeInstructionPair(code, pc);
                if (p.iBit)
                    continue;
                const uint32_t opHi = (p.lower >> 25) & 0x7Fu;
                if (opHi == 0x21u || opHi == 0x25u)
                    jrTargets.push_back((pc + 16u) & kPcMask);
            }
            std::sort(jrTargets.begin(), jrTargets.end());
            jrTargets.erase(std::unique(jrTargets.begin(), jrTargets.end()), jrTargets.end());
        }

        int node(const St &s)
        {
            const std::string k = s.key();
            auto it = ids.find(k);
            if (it != ids.end())
                return it->second;
            const int id = static_cast<int>(states.size());
            ids.emplace(k, id);
            states.push_back(s);
            work.push_back(s);
            if (states.size() > kMaxNodes)
            {
                failed = true;
                failReason = "too many states";
            }
            return id;
        }

        std::map<std::string, std::string> handoffNames;
        std::string handoff(const St &s, bool dynPc = false)
        {
            const std::string init = handoffInit(s, dynPc);
            auto it = handoffNames.find(init);
            if (it == handoffNames.end())
            {
                const std::string hn = name + "H" + std::to_string(handoffCount++);
                handoffs << "const vu1aot::Handoff " << hn << " = " << init << ";\n";
                it = handoffNames.emplace(init, hn).first;
            }
            return "{ c.handoff = &" + it->second + "; return 1; }";
        }

        int freeVf(const St &s, int avoid = -1) const
        {
            for (int k = 0; k < 16; ++k)
            {
                bool used = k == avoid;
                for (const auto &e : s.vf) used |= e.slot == k;
                if (!used) return k;
            }
            return -1;
        }
        int freeVi(const St &s) const
        {
            for (int k = 0; k < 8; ++k)
            {
                bool used = false;
                for (const auto &e : s.vi) used |= e.slot == k;
                if (!used) return k;
            }
            return -1;
        }
        int freeAcc(const St &s) const
        {
            for (int k = 0; k < 4; ++k)
            {
                bool used = false;
                for (const auto &e : s.acc) used |= e.slot == k;
                if (!used) return k;
            }
            return -1;
        }
        int freeFlag(const St &s, int avoid = -1) const
        {
            for (int k = 0; k < 8; ++k)
                if (!s.fl[k].valid && k != avoid) return k;
            return -1;
        }

        static void addVfWrite(St &s, uint8_t reg, uint8_t lanes, uint8_t rel, int slot)
        {
            for (auto &e : s.vf)
                if (e.reg == reg)
                    e.live = static_cast<uint8_t>(e.live & ~lanes);
            std::vector<PVf> keep;
            for (const auto &e : s.vf)
                if (e.live) keep.push_back(e);
            s.vf = keep;
            s.vf.push_back({reg, lanes, rel, static_cast<uint8_t>(slot)});
            std::sort(s.vf.begin(), s.vf.end(), [](const PVf &a, const PVf &b) { return a.slot < b.slot; });
            s.drain = std::max(s.drain, rel);
        }

        // Next-state pc/branch logic after a pair (branch set by this pair: taken/target).
        // Returns false when the next pc is the dynamic JR target.
        static void advancePc(St &s, uint32_t pc, bool setBranch, uint32_t target, bool targetDyn, bool &jumpDyn)
        {
            if (setBranch)
            {
                s.brPending = 1;
                s.brTarget = targetDyn ? 0u : target;
                s.brDyn = targetDyn ? 1 : 0;
                s.brDelay = 1;
            }
            uint32_t next = pc + 8u;
            if (next >= kCodeSize)
                next = 0u;
            jumpDyn = false;
            if (s.brPending)
            {
                if (s.brDelay == 0)
                {
                    jumpDyn = s.brDyn != 0;
                    next = s.brTarget & kPcMask;
                    s.brPending = 0;
                    s.brDyn = 0;
                    s.brTarget = 0;
                }
                else
                    --s.brDelay;
            }
            s.pc = next;
        }

        // Emit the end of the program (after this pair): flush everything.
        void emitEnd(St s, Out &o, bool jumpDyn)
        {
            const int m = s.maxRel();
            St t = s;
            shift(t, m, o);
            o << "  {\n    uint64_t end = c.cycle + " << m << "u;\n";
            o << "    if (c.kickActive) { const uint64_t e = c.kickPredictEnd(c); c.kickAdvance(c, e); if (e > end) end = e; }\n";
            o << "    c.cycle = end;\n";
            o << "    c.st->pc = " << (jumpDyn ? std::string("c.dynTarget") : std::to_string(s.pc) + "u") << ";\n";
            o << "    c.st->branchPending = " << (s.brPending ? "true" : "false") << ";\n";
            o << "    c.st->branchDelay = " << int(s.brDelay) << "u;\n";
            o << "    return 0;\n  }\n";
        }

        void emitNode(int id)
        {
            St s = states[id];
            const uint32_t pc = s.pc;
            covered.insert(pc);
            curNode = id;
            if (static_cast<int>(nodeCode.size()) <= id)
                nodeCode.resize(id + 1);
            Out &o = nodeCode[id];
            o << "N" << id << ": // pc " << hex(pc) << "\n{\n";
            const Pair p = vu.decodeInstructionPair(code, pc);
            const Usage &U = p.upperUsage;
            const Usage &L = p.lowerUsage;

            // Pairs the interpreter must run itself.
            bool give = U.reserved || L.reserved;
            const uint32_t upperOp = p.upper & 0x3Fu;
            const uint32_t upperSpecial = (p.upper & 3u) | ((p.upper >> 4) & 0x7Cu);
            const uint8_t udest = DEST(p.upper);
            // Raw upper destination register (also for writes to VF0, which the
            // usage table drops but the same pair's lower would observe).
            int rawUpperReg = -1;
            if (upperOp <= 0x2Fu)
                rawUpperReg = FD(p.upper);
            else if (upperOp >= 0x3Cu && ((upperSpecial >= 0x10u && upperSpecial <= 0x17u) || upperSpecial == 0x1Du))
                rawUpperReg = FT(p.upper);
            if (!p.iBit && rawUpperReg == 0 && udest != 0 && VU1Interpreter::vfReadLanes(L, 0) != 0)
                give = true;
            if (give)
            {
                ++handoffNodes;
                o << "  " << handoff(s) << "\n}\n";
                return;
            }
            if (p.dBit)
                o << "  if (c.st->dBitEnabled) " << handoff(s) << "\n";
            if (p.tBit)
                o << "  if (c.st->tBitEnabled) " << handoff(s) << "\n";

            // Stall.
            int stall = 0;
            const Usage *usages[2] = {&U, &L};
            for (const Usage *u : usages)
            {
                for (int r = 0; r < u->vfReadCount; ++r)
                {
                    const auto &rd = u->vfRead[r];
                    for (const auto &e : s.vf)
                        if (e.reg == rd.reg && (e.live & rd.lanes))
                            stall = std::max<int>(stall, e.rel);
                }
                for (uint32_t m = u->viRead & 0xFFFEu; m; m &= m - 1)
                {
                    const int reg = std::countr_zero(m);
                    for (const auto &e : s.vi)
                        if (e.reg == reg)
                            stall = std::max<int>(stall, e.rel);
                }
                if (u->accRead)
                    for (const auto &e : s.acc)
                        if (e.live & u->accRead)
                            stall = std::max<int>(stall, e.rel);
            }
            if (L.pipeline == VU1Interpreter::PipelineFdiv && s.fdiv.valid)
                stall = std::max<int>(stall, s.fdiv.rel);
            if (L.pipeline == VU1Interpreter::PipelineEfu)
                stall = std::max<int>(stall, s.efuRes);
            if (L.waitQ && s.fdiv.valid)
                stall = std::max<int>(stall, s.fdiv.rel);
            if (L.waitP)
                for (const auto &e : s.efu)
                    if (e.valid)
                        stall = std::max<int>(stall, e.rel);

            // Budget check: decided in assemble() (claude-vu1v2). Only check points keep one,
            // covering every node up to the next check point; handing back early is exact.
            if (static_cast<int>(info.size()) <= id)
                info.resize(id + 1);
            info[id].stall = stall;
            info[id].handoff = handoff(s);
            o << std::string("\x02") + std::to_string(id) + "\x02";
            shift(s, stall, o);
            if (stall)
                o << "  c.cycle += " << stall << "u;\n";

            const bool isKick = !p.iBit && L.pipeline == VU1Interpreter::PipelineXgkick;
            info[id].kick = isKick;
            if (isKick)
            {
                // A transfer still running delays XGKICK until it ends.
                o << "  if (c.kickActive)\n  {\n";
                o << "    const uint64_t e = c.kickPredictEnd(c);\n";
                o << "    if (e > c.cycle && e >= c.limit) " << handoff(s) << "\n";
                o << "    c.kickAdvance(c, e);\n";
                o << "    if (e > c.cycle)\n    {\n";
                const int m = s.maxRel();
                o << "      const uint64_t d = e - c.cycle;\n";
                if (m > 0)
                {
                    o << "      switch (d)\n      {\n";
                    for (int d = 1; d < m; ++d)
                    {
                        St t = s;
                        o << "      case " << d << ":\n      {\n";
                        shift(t, d, o);
                        o << "        c.cycle = e;\n";
                        o << "        " << jumpTo(node(t)) << "\n      }\n";
                    }
                    o << "      default:\n      {\n";
                    St t = s;
                    shift(t, m, o);
                    o << "        c.cycle = e;\n";
                    o << "        " << jumpTo(node(t)) << "\n      }\n      }\n";
                }
                else
                {
                    o << "      c.cycle = e;\n";
                }
                o << "    }\n  }\n";
            }

            // Issue.
            o << "  {\n";
            int newFlags[2] = {-1, -1};
            int nNew = 0;
            const uint8_t upperWriteReg = U.vfWrite.reg;
            const uint8_t upperWriteLanes = U.vfWrite.lanes;
            bool isFmac = false;
            // Upper results go straight to temporaries; commits come later.
            int upperVfSlot = -1;
            if (upperWriteReg != 0)
            {
                upperVfSlot = freeVf(s);
                if (upperVfSlot < 0) { failed = true; failReason = "vf temps"; }
            }
            int upperAccSlot = -1;
            if (U.accWrite)
            {
                upperAccSlot = freeAcc(s);
                if (upperAccSlot < 0) { failed = true; failReason = "acc temps"; }
            }
            const std::string upperDst = upperVfSlot >= 0 ? "c.vfv[" + std::to_string(upperVfSlot) + "]"
                                       : upperAccSlot >= 0 ? "c.accv[" + std::to_string(upperAccSlot) + "]"
                                                           : std::string("vu1aot::t_discard");
            {
                // Classify upper.
                const bool special = upperOp >= 0x3Cu;
                const uint32_t op = special ? upperSpecial : upperOp;
                vu1aot::Kind kind{};
                vu1aot::Rhs rhs{};
                isFmac = vu1aot::fmacKind(p.upper, kind, rhs);
                const bool isPlain = (!special && ((op >= 0x10u && op <= 0x17u) || op == 0x1Du || op == 0x1Fu || op == 0x2Bu || op == 0x2Fu)) ||
                                     (special && ((op >= 0x10u && op <= 0x17u) || op == 0x1Du));
                const bool isClip = special && op == 0x1Fu;
                if (isFmac)
                {
                    int f = -1;
                    if (udest != 0)
                    {
                        f = freeFlag(s);
                        if (f < 0) { failed = true; failReason = "flag pipeline full"; }
                        else
                        {
                            s.fl[f] = {1, 4, 1, 1, 0, 0};
                            newFlags[nNew++] = f;
                        }
                    }
                    o << "    vu1aot::fmacI<" << hex(p.upper) << ">(c, " << upperDst << ", " << f << ");\n";
                }
                else if (isPlain)
                {
                    if (upperVfSlot >= 0)
                        o << "    vu1aot::plainT<" << hex(p.upper) << ">(c, " << upperDst << ");\n";
                }
                else if (isClip)
                {
                    const int f = freeFlag(s);
                    if (f < 0) { failed = true; failReason = "flag pipeline full"; }
                    else
                    {
                        o << "    c.workingClip = ((c.workingClip << 6) | vu1aot::clipT<" << hex(p.upper) << ">(c)) & 0xFFFFFFu;\n";
                        o << "    c.flClip[" << f << "] = c.workingClip;\n";
                        s.fl[f] = {1, 4, 0, 0, 0, 1};
                        newFlags[nNew++] = f;
                    }
                }
            }

            if (p.iBit)
            {
                float imm;
                std::memcpy(&imm, &p.lower, 4);
                o << "    c.st->i = vu1aot::normOp(std::bit_cast<float>(" << hex(p.lower) << "));\n";
            }

            // Lower.
            bool setBranch = false, condBranch = false, dynTarget = false;
            uint32_t staticTarget = 0;
            int lowerVfSlot = -1;
            const uint32_t viWriteMask = L.viWrite & 0xFFFEu;
            const int writtenVi = viWriteMask ? std::countr_zero(viWriteMask) : 0;
            const bool hasLowerVf = !p.iBit && L.vfWrite.reg != 0 && p.suppressedLowerVf != L.vfWrite.reg;
            const uint32_t opHi = (p.lower >> 25) & 0x7Fu;
            const uint32_t funct2 = (p.lower & 3u) | ((p.lower >> 4) & 0x7Cu);
            const bool lowerSpecial = opHi == 0x40u && (p.lower & 0x3Fu) >= 0x3Cu;
            if (!p.iBit && !(p.lower == 0u || p.lower == 0x8000033Cu))
            {
                o << "    vu1aot::LowerOut lo;\n";
                // Stage 3 (claude-vu1v2): simple lower ops (loads/stores, integer ALU, branches)
                // use the force-inlined copy; with the word constant they become a few instructions.
                const bool inlineLower = [&]
                {
                    if (opHi == 0x00u || opHi == 0x01u || opHi == 0x04u || opHi == 0x05u || opHi == 0x08u ||
                        opHi == 0x09u || opHi == 0x20u || opHi == 0x21u || (opHi >= 0x28u && opHi <= 0x2Fu))
                        return true;
                    if (opHi != 0x40u)
                        return false;
                    const uint32_t funct = p.lower & 0x3Fu;
                    if (funct == 0x30u || funct == 0x31u || funct == 0x32u || funct == 0x34u || funct == 0x35u)
                        return true;
                    return funct >= 0x3Cu && (funct2 == 0x30u || funct2 == 0x31u || funct2 == 0x34u || funct2 == 0x35u);
                }();
                o << (inlineLower ? "    vu1aot::lowerI<" : "    vu1aot::lowerT<") << hex(p.lower) << ">(c, " << pc << "u, " << int(s.bkValid ? s.bkReg : 0) << ", lo);\n";
                if (writtenVi != 0 && L.delaysNextBranchRead)
                    o << "    const int32_t oldVi = c.st->vi[" << writtenVi << "];\n";
                // Upper writes VF temporaries before the lower ones (queue order).
                if (upperWriteReg != 0 && upperVfSlot >= 0)
                    addVfWrite(s, upperWriteReg, upperWriteLanes, static_cast<uint8_t>(U.vfLatency ? U.vfLatency : U.latency), upperVfSlot);
                if (hasLowerVf)
                {
                    lowerVfSlot = freeVf(s);
                    if (lowerVfSlot < 0) { failed = true; failReason = "vf temps"; }
                    else
                    {
                        o << "    _mm_store_ps(c.vfv[" << lowerVfSlot << "], _mm_load_ps(lo.vf));\n";
                        addVfWrite(s, L.vfWrite.reg, L.vfWrite.lanes, static_cast<uint8_t>(L.vfLatency ? L.vfLatency : L.latency), lowerVfSlot);
                    }
                }
                if (writtenVi != 0)
                {
                    // Older in-flight write to the same register is dropped.
                    std::vector<PVi> keep;
                    for (const auto &e : s.vi) if (e.reg != writtenVi) keep.push_back(e);
                    s.vi = keep;
                    const int k = freeVi(s);
                    if (k < 0) { failed = true; failReason = "vi temps"; }
                    else
                    {
                        const uint8_t rel = static_cast<uint8_t>(L.viLatency ? L.viLatency : L.latency);
                        o << "    c.viv[" << k << "] = lo.vi;\n";
                        s.vi.push_back({static_cast<uint8_t>(writtenVi), rel, static_cast<uint8_t>(k)});
                        std::sort(s.vi.begin(), s.vi.end(), [](const PVi &a, const PVi &b) { return a.slot < b.slot; });
                        s.drain = std::max(s.drain, rel);
                    }
                }
                // Stores.
                const bool isStore = opHi == 0x01u || opHi == 0x05u ||
                                     (lowerSpecial && (funct2 == 0x35u || funct2 == 0x37u || funct2 == 0x3Fu));
                if (isStore)
                {
                    int k = -1;
                    for (int j = 0; j < 8; ++j) if (!s.stq[j].valid) { k = j; break; }
                    if (k < 0) { failed = true; failReason = "store queue"; }
                    else
                    {
                        o << "    c.stAddr[" << k << "] = lo.addr; c.stMask[" << k << "] = " << int(DEST(p.lower))
                          << "; _mm_store_si128(reinterpret_cast<__m128i *>(c.stWords[" << k << "]), _mm_load_si128(reinterpret_cast<const __m128i *>(lo.words)));\n";
                        s.stq[k] = {1, 1};
                    }
                }
                if (lowerSpecial && (funct2 == 0x38u || funct2 == 0x39u || funct2 == 0x3Au))
                {
                    o << "    c.fdivVal = lo.q; c.fdivDi = lo.qDi;\n";
                    s.fdiv = {1, static_cast<uint8_t>(L.latency)};
                }
                if (L.pipeline == VU1Interpreter::PipelineEfu && !L.waitP)
                {
                    int k = -1;
                    for (int j = 0; j < 2; ++j) if (!s.efu[j].valid) { k = j; break; }
                    if (k < 0) { failed = true; failReason = "efu"; }
                    else
                    {
                        o << "    c.efuVal[" << k << "] = lo.p;\n";
                        s.efu[k] = {1, static_cast<uint8_t>(L.latency)};
                        s.efuRes = static_cast<uint8_t>(L.latency > 0 ? L.latency - 1 : 0);
                    }
                }
                if (opHi == 0x11u) // FCSET
                {
                    for (int j = 0; j < nNew; ++j) s.fl[newFlags[j]].wc = 0;
                    const int f = freeFlag(s);
                    if (f < 0) { failed = true; failReason = "flag pipeline full"; }
                    else
                    {
                        o << "    c.workingClip = lo.imm; c.flClip[" << f << "] = c.workingClip;\n";
                        s.fl[f] = {1, 4, 0, 0, 0, 1};
                    }
                }
                if (opHi == 0x15u) // FSSET
                {
                    for (int j = 0; j < nNew; ++j) s.fl[newFlags[j]].ws = 0;
                    const int f = freeFlag(s);
                    if (f < 0) { failed = true; failReason = "flag pipeline full"; }
                    else
                    {
                        o << "    c.flStatus[" << f << "] = lo.imm & 0xFC0u;\n";
                        s.fl[f] = {1, 4, 0, 0, 1, 0};
                    }
                }
                if (L.pipeline == VU1Interpreter::PipelineXgkick)
                    o << "    c.kickStart(c, lo.addr);\n";
                if (L.pipeline == VU1Interpreter::PipelineBranch)
                {
                    setBranch = true;
                    if (opHi >= 0x28u)
                        o << "    if (lo.taken) c.st->branchTarget = lo.target;\n";
                    else
                        o << "    c.st->branchTarget = lo.target;\n";
                    if (opHi == 0x20u || opHi == 0x21u)
                        staticTarget = (pc + 8u + IMM11(p.lower) * 8u) & kPcMask;
                    else if (opHi == 0x24u || opHi == 0x25u)
                        dynTarget = true;
                    else
                    {
                        condBranch = true;
                        staticTarget = (pc + 8u + IMM11(p.lower) * 8u) & kPcMask;
                    }
                }
                // Branch backup for the next pair.
                s.bkValid = 0;
                s.bkReg = 0;
                if (writtenVi != 0 && L.delaysNextBranchRead)
                {
                    o << "    c.bk = oldVi;\n";
                    s.bkValid = 1;
                    s.bkReg = static_cast<uint8_t>(writtenVi);
                }
            }
            else
            {
                if (upperWriteReg != 0 && upperVfSlot >= 0)
                    addVfWrite(s, upperWriteReg, upperWriteLanes, static_cast<uint8_t>(U.vfLatency ? U.vfLatency : U.latency), upperVfSlot);
                s.bkValid = 0;
                s.bkReg = 0;
            }
            if (upperAccSlot >= 0)
            {
                // ACC lanes written by an older in-flight ACC write are dropped.
                for (auto &e : s.acc) e.live = static_cast<uint8_t>(e.live & ~U.accWrite);
                std::vector<PAcc> keep;
                for (const auto &e : s.acc) if (e.live) keep.push_back(e);
                s.acc = keep;
                s.acc.push_back({U.accWrite, 1, static_cast<uint8_t>(upperAccSlot)});
                std::sort(s.acc.begin(), s.acc.end(), [](const PAcc &a, const PAcc &b) { return a.slot < b.slot; });
                s.drain = std::max<uint8_t>(s.drain, 1);
            }
            (void)lowerVfSlot;

            // One cycle passes.
            shift(s, 1, o);
            o << "    c.cycle += 1u;\n";

            const bool ending = s.ebit != 0;
            if (!ending && p.eBit)
                s.ebit = 1;

            auto finish = [&](St t, bool set, uint32_t target, bool tdyn, const char *indent)
            {
                bool jumpDyn = false;
                advancePc(t, pc, set, target, tdyn, jumpDyn);
                if (ending)
                {
                    t.ebit = 0;
                    Out e;
                    emitEnd(t, e, jumpDyn);
                    o << e.s;
                    return;
                }
                if (jumpDyn)
                {
                    o << indent << handoff(t, true) << "\n";
                    return;
                }
                o << indent << jumpTo(node(t)) << "\n";
            };

            if (condBranch)
            {
                o << "    if (lo.taken)\n    {\n";
                finish(s, true, staticTarget, false, "      ");
                o << "    }\n";
                finish(s, false, 0, false, "    ");
            }
            else if (dynTarget)
            {
                if (!jrTargets.empty() && jrTargets.size() <= 64)
                {
                    o << "    switch (lo.target)\n    {\n";
                    for (uint32_t t : jrTargets)
                    {
                        o << "    case " << t << "u:\n    {\n";
                        finish(s, true, t, false, "      ");
                        o << "    }\n";
                    }
                    o << "    default: break;\n    }\n";
                }
                o << "    c.dynTarget = lo.target;\n";
                finish(s, true, 0, true, "    ");
            }
            else
                finish(s, setBranch, staticTarget, false, "    ");
            o << "  }\n}\n";
            info[id].limitChange = o.s.find("commitStore") != std::string::npos || o.s.find("kickStart") != std::string::npos;
        }

        bool run()
        {
            St s0;
            s0.pc = entry;
            node(s0);
            int next = 0;
            while (next < static_cast<int>(states.size()) && !failed)
            {
                work.pop_front();
                emitNode(next++);
            }
            if (!failed)
                assemble();
            return !failed;
        }
    };

    std::vector<uint32_t> g_extraJr;

    struct Input
    {
        std::vector<uint8_t> code;
        uint32_t entry;
    };

    void readFile(const char *path, std::vector<Input> &inputs)
    {
        FILE *f = std::fopen(path, "rb");
        if (!f)
        {
            std::fprintf(stderr, "cannot open %s\n", path);
            std::exit(2);
        }
        std::vector<uint8_t> data;
        uint8_t buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
            data.insert(data.end(), buf, buf + n);
        std::fclose(f);
        size_t off = 0;
        while (off + 8 <= data.size())
        {
            uint32_t magic;
            std::memcpy(&magic, &data[off], 4);
            if (magic == 0x31435556u) // VUC1
            {
                uint32_t h[9];
                std::memcpy(h, &data[off], sizeof(h));
                off += sizeof(h);
                VU1State initial;
                std::memcpy(&initial, &data[off], sizeof(initial));
                off += 2 * h[5];
                Input in;
                in.code.assign(&data[off], &data[off] + h[2]);
                in.entry = initial.pc;
                off += h[2] + h[3] + h[4];
                if (in.code.size() == kCodeSize)
                    inputs.push_back(std::move(in));
            }
            else if (magic == 0x31544F41u) // AOT1: magic, entry, code[16K]
            {
                Input in;
                std::memcpy(&in.entry, &data[off + 4], 4);
                in.code.assign(&data[off + 8], &data[off + 8] + kCodeSize);
                off += 8 + kCodeSize;
                inputs.push_back(std::move(in));
            }
            else
            {
                std::fprintf(stderr, "%s: unknown record at %zu\n", path, off);
                std::exit(2);
            }
        }
    }

    uint64_t fnv(const void *p, size_t n, uint64_t h = 14695981039346656037ull)
    {
        const auto *b = static_cast<const uint8_t *>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
        return h;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: aot_gen out.cpp inputs...\n");
        return 2;
    }
    std::vector<Input> inputs;
    for (int i = 2; i < argc; ++i)
    {
        if (std::strncmp(argv[i], "--jr=", 5) == 0)
        {
            // Extra JR/JALR targets (comma-separated hex pcs), e.g. jump-table entries seen at run time.
            for (char *q = argv[i] + 5; *q;)
            {
                char *end = nullptr;
                const unsigned long v = std::strtoul(q, &end, 16);
                if (end == q)
                    break;
                g_extraJr.push_back(static_cast<uint32_t>(v));
                q = (*end == ',') ? end + 1 : end;
            }
            continue;
        }
        readFile(argv[i], inputs);
    }

    auto vu = std::make_unique<VU1Interpreter>(VU1Interpreter::Unit::VU1);
    std::set<uint64_t> seenInput;
    std::map<uint64_t, int> seenProgram;
    Out out;
    out << "// Generated by aot_gen. Do not edit.\n#include \"vu1_aot_rt.h\"\n\n";
    out << "#pragma warning(disable : 4102 4189)\n\nnamespace\n{\n";
    std::vector<std::string> table;
    int translated = 0, failedCount = 0, totalNodes = 0;
    for (const Input &in : inputs)
    {
        const uint64_t ik = fnv(in.code.data(), in.code.size(), in.entry);
        if (!seenInput.insert(ik).second)
            continue;
        const std::string name = "P" + std::to_string(translated + failedCount);
        Translator t(in.code.data(), *vu, in.entry & kPcMask, name, g_extraJr);
        if (!t.run())
        {
            ++failedCount;
            std::fprintf(stderr, "entry %04x: not translated (%s)\n", in.entry, t.failReason.c_str());
            continue;
        }
        // Programs are identified by the words they can execute.
        std::vector<uint32_t> pcs(t.covered.begin(), t.covered.end());
        uint64_t key = fnv(&in.entry, 4);
        for (uint32_t pc : pcs)
            key = fnv(&in.code[pc], 8, fnv(&pc, 4, key));
        if (seenProgram.count(key))
            continue;
        seenProgram[key] = 1;
        ++translated;
        totalNodes += static_cast<int>(t.states.size());
        out << "// entry " << hex(in.entry) << ": " << static_cast<unsigned>(t.states.size()) << " blocks, "
            << static_cast<unsigned>(pcs.size()) << " pairs\n";
        out << "const vu1aot::ProgramWord " << name << "W[] = {\n";
        for (uint32_t pc : pcs)
        {
            uint32_t lo, up;
            std::memcpy(&lo, &in.code[pc], 4);
            std::memcpy(&up, &in.code[pc + 4], 4);
            out << "  {" << (pc / 8u) << ", " << hex(lo) << ", " << hex(up) << "},\n";
        }
        out << "};\n";
        out << t.handoffs.s;
        out << t.body.s;
        char buf[160];
        std::snprintf(buf, sizeof(buf), "  {%uu, %uu, %sW, %s, 0x%llXull},\n", in.entry, static_cast<unsigned>(pcs.size()),
                      name.c_str(), name.c_str(), static_cast<unsigned long long>(key));
        table.push_back(buf);
        std::fprintf(stderr, "entry %04x: %zu blocks, %zu pairs\n", in.entry, t.states.size(), pcs.size());
    }
    out << "}\n\nnamespace vu1aot\n{\n    extern const Program g_programs[] = {\n";
    for (const auto &line : table)
        out << line;
    if (table.empty())
        out << "  {0u, 0u, nullptr, nullptr, 0ull},\n";
    out << "    };\n    extern const uint32_t g_programCount = " << static_cast<unsigned>(table.size()) << "u;\n}\n";

    FILE *f = std::fopen(argv[1], "wb");
    if (!f)
        return 3;
    std::fwrite(out.s.data(), 1, out.s.size(), f);
    std::fclose(f);
    std::fprintf(stderr, "translated=%d failed=%d blocks=%d\n", translated, failedCount, totalNodes);
    return 0;
}
