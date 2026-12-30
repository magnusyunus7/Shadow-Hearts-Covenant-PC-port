"""Test only: GS_FRONTEND_frontq.cpp -> GS_FRONTEND_rowab.cpp. Full-screen sprites by the helpers while late (PS2X_GS_ROW_SPRITE=1) on and off in turns of 1 s, [ab] lines for claude-boss/abpair.py."""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h/'GS_FRONTEND_frontq.cpp').read_bytes().decode('utf-8')
nl='\r\n' if '\r\n' in s else '\n'
def rep(a,b):
    global s
    a=a.replace('\n',nl); b=b.replace('\n',nl); assert s.count(a)==1,(s.count(a),a); s=s.replace(a,b)
rep('int ps2x_gsRowMode();\n','''int ps2x_gsRowMode();
extern uint32_t g_ps2xFrameNo;
static bool abRowTurn()
{
    using C = std::chrono::steady_clock;
    static uint32_t f0 = 0; static int state = 1, phase = 0; static C::time_point start = C::now(), from = start;
    const auto now = C::now(); const double t = std::chrono::duration<double>(now - start).count();
    if (phase == 0 && t >= 0.25) { phase = 1; from = now; f0 = g_ps2xFrameNo; }
    else if (t >= 1.0)
    {
        const double d = std::chrono::duration<double>(now - from).count(); const uint32_t n = g_ps2xFrameNo - f0;
        if (phase == 1 && d > 0.3) std::fprintf(stderr, "[ab] %d %.3f %u %u\\n", state, d, n, n);
        state ^= 1; phase = 0; start = now;
    }
    return state != 0;
}
''')
rep('            return now < m_lateUntil;\n','            return abRowTurn() && now < m_lateUntil;\n')
(h/'GS_FRONTEND_rowab.cpp').write_bytes(s.encode('utf-8'))
