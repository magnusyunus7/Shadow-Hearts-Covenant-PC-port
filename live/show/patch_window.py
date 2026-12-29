"""ps2_runtime_fusion.cpp from claude-hotgen's: the window shows a picture when the GS thread has finished one, and only when it differs from the one shown.
Before, it ran on a 60 Hz clock of its own and showed every picture of the 30 a second twice. PS2X_SHOW_NEW=0 = before. PS2X_PANEL=0 = start without the F1 panel (tests)."""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h.parent/'claude-hotgen'/'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""uint32_t ps2x_gsHeldFlips();

static void UploadFrame(""","""uint32_t ps2x_gsHeldFlips();
// claude-show (GS_FRONTEND.cpp): number of the newest VBlank picture, 0 without them; waits until there is a newer one than 'after'.
uint64_t ps2x_gsSnapSeq();
void ps2x_gsWaitSnap(uint64_t after, uint32_t ms);
namespace ImGui
{
    int GetFrameCount();
}
namespace
{
    bool showOnNew()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_SHOW_NEW");
            const bool r = !(v && v[0] == '0');
            std::fprintf(stderr, r ? "[frame:show] each new picture is shown once, when it is ready (PS2X_SHOW_NEW=0 = off)\\n"
                                   : "[frame:show] the window runs on its own 60 Hz clock (PS2X_SHOW_NEW=0)\\n");
            return r;
        }();
        return on;
    }
    // Main thread only.
    struct ShowState
    {
        using Clock = std::chrono::steady_clock;
        bool changed = false;    // UploadFrame put another picture into the texture
        uint64_t seq = 0u;       // the VBlank picture last looked at
        std::vector<uint8_t> shown;
        Clock::time_point lastChange{}, lastDraw{};
        int width = 0, height = 0;
        bool focused = false, panel = true;
        uint32_t draws = 0u;

        bool inputBefore = false;
        static bool panelInput()
        {
            const Vector2 moved = GetMouseDelta();
            if (moved.x != 0.0f || moved.y != 0.0f || GetMouseWheelMove() != 0.0f)
                return true;
            for (int b = 0; b <= MOUSE_BUTTON_MIDDLE; ++b)
                if (IsMouseButtonDown(b) || IsMouseButtonPressed(b))
                    return true;
            for (int k = KEY_SPACE; k <= KEY_KB_MENU; ++k)
                if (IsKeyDown(k) || IsKeyPressed(k))
                    return true;
            return false;
        }

        bool mustDraw(Clock::time_point now)
        {
            const int w = GetScreenWidth(), h = GetScreenHeight();
            const bool f = IsWindowFocused();
            const bool other = w != width || h != height || f != focused || IsWindowResized();
            width = w;
            height = h;
            focused = f;
            // The open F1 panel: also at each key or mouse input, and at least 20 times a second.
            const bool inputNow = panel && panelInput();
            const bool input = inputNow || inputBefore; // before: for the release
            inputBefore = inputNow;
            return changed || input || other || IsKeyPressed(KEY_F1) || now - lastDraw >= std::chrono::milliseconds(panel ? 50 : 200);
        }
        // Until the next picture is ready, or a little more than a VBlank for the keys and the pad.
        void wait(Clock::time_point started)
        {
            const auto limit = started + std::chrono::milliseconds(20);
            const auto sleepTo = [](Clock::time_point t)
            {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(t - Clock::now()).count();
                if (left > 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(left));
            };
            if (ps2x_gsSnapSeq() == 0u)
            {
                sleepTo(started + std::chrono::milliseconds(16));
                return;
            }
            if (ps2x_gsHeldFlips() == 0u)
            {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(limit - Clock::now()).count();
                if (left > 0)
                    ps2x_gsWaitSnap(seq, static_cast<uint32_t>(left));
            }
            // Pictures that come close together still stay on screen for most of a VBlank each.
            if (ps2x_gsHeldFlips() > 0u)
                sleepTo(lastChange + std::chrono::milliseconds(14));
        }
    };
    ShowState g_show;
}

static void UploadFrame(""")
sub("""    const bool needsLatch = !s_hasLatchedInitialFrame || currentTick != s_lastPresentationTick ||
                            ps2x_gsHeldFlips() > 0u; // claude-steady
""","""    const uint64_t snapSeq = showOnNew() ? ps2x_gsSnapSeq() : 0u; // claude-show
    const bool needsLatch = !s_hasLatchedInitialFrame ||
                            (snapSeq != 0u ? snapSeq != g_show.seq : currentTick != s_lastPresentationTick) ||
                            ps2x_gsHeldFlips() > 0u; // claude-steady
    g_show.seq = snapSeq;
""")
sub("""        if (framePacer().on) // claude-steady: a waiting frame may be due
        {
""","""        if (framePacer().on) // claude-steady: a waiting frame may be due
        {
            g_show.changed = true;
""")
sub("""        UpdateTexture(tex, blank.data);
        UnloadImage(blank);
        outWidth = FB_WIDTH;
""","""        UpdateTexture(tex, blank.data);
        UnloadImage(blank);
        g_show.changed = true;
        g_show.shown.clear();
        outWidth = FB_WIDTH;
""")
sub("""    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;
    s_lastWidth = width;
""","""    if (width != s_lastWidth || height != s_lastHeight || framePacer().on)
        g_show.changed = true;
    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;
    s_lastWidth = width;
""")
sub("""    if (!pacer.on)
        UpdateTexture(tex, s_uploadBuffer.data());
""","""    if (!pacer.on)
    {
        if (!showOnNew())
            UpdateTexture(tex, s_uploadBuffer.data());
        else if (g_show.shown != s_uploadBuffer) // claude-show
        {
            UpdateTexture(tex, s_uploadBuffer.data());
            g_show.shown.swap(s_uploadBuffer);
            g_show.changed = true;
            g_show.lastChange = std::chrono::steady_clock::now();
        }
    }
""")
sub("""            std::fprintf(stderr, "[frame:rate] tick=%llu uploads_per_s=%.2f guest_vblank_per_s=%.2f size=%ux%u\\n",
""","""            std::fprintf(stderr, "[frame:show] window drawn %.1f times a second\\n", g_show.draws / seconds);
            g_show.draws = 0u;
            std::fprintf(stderr, "[frame:rate] tick=%llu uploads_per_s=%.2f guest_vblank_per_s=%.2f size=%ux%u\\n",
""")
sub("        SetTargetFPS(60);\n","        SetTargetFPS(showOnNew() ? 0 : 60); // claude-show: 0 = the loop in run() waits, not EndDrawing\n")
sub("""        UploadFrame(frameTex, this, presentWidth, presentHeight);

        BeginDrawing();
""","""        const auto loopStarted = std::chrono::steady_clock::now(); // claude-show
        g_show.changed = false;
        UploadFrame(frameTex, this, presentWidth, presentHeight);
        static bool panelAllowed = []
        {
            const char *v = std::getenv("PS2X_PANEL");
            return !(v && v[0] == '0');
        }();
        if (!showOnNew() || g_show.mustDraw(loopStarted))
        {
        ++g_show.draws;
        g_show.lastDraw = loopStarted;
        BeginDrawing();
""")
sub("""        if (m_debugUiInitialized && m_debugUiDrawCallback)
        {
            m_debugUiDrawCallback(*this, m_debugUiUserData);
        }
        EndDrawing();
""","""        if (m_debugUiInitialized && m_debugUiDrawCallback && panelAllowed)
        {
            const int frames = ImGui::GetFrameCount();
            m_debugUiDrawCallback(*this, m_debugUiUserData);
            g_show.panel = ImGui::GetFrameCount() != frames; // the F1 panel is open
        }
        else
            g_show.panel = false;
        panelAllowed = panelAllowed || IsKeyPressed(KEY_F1);
        EndDrawing();
        }
        else
            PollInputEvents(); // EndDrawing does this otherwise
        if (showOnNew())
            g_show.wait(loopStarted);
""")
(h/'ps2_runtime_fusion.cpp').write_text(s,encoding='utf-8')
