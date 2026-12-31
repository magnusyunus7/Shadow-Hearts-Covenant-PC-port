"""ps2_runtime_fusion.cpp (here) from claude-swmisc's, for players:
- the picture fills 4:3 as on a TV, whether the game draws 512 or 640 pixels a row (PS2X_ASPECT=0 = one to one as before)
- F11 = full screen on and off, PS2X_FULLSCREEN=1 = start with it; the mouse pointer is hidden there unless the F1 panel is open
- PS2X_WINDOW=<height>|auto: size of the window at the start (auto = the largest of 480, 720, 960, 1200, 1440 that takes at most 85% of the screen)
- smooth scaling (PS2X_SMOOTH=0 = as before)
- a line on the picture while the game asks for the other disc; window title "Shadow Hearts: Covenant\""""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h.parent/'claude-swmisc'/'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub('bool PS2Runtime::initialize(const char *title)\n{\n','''namespace
{
    // claude-release: switches for players, read once
    bool playerSwitch(const char *name, bool def)
    {
        const char *v = std::getenv(name);
        return v && *v ? v[0] != '0' : def;
    }
#if !defined(PLATFORM_VITA)
    void playerWindow()
    {
        const char *v = std::getenv("PS2X_WINDOW");
        const int monitor = GetCurrentMonitor(), mw = GetMonitorWidth(monitor), mh = GetMonitorHeight(monitor);
        if (v && *v && mw > 0 && mh > 0)
        {
            int height = std::atoi(v);
            if (height <= 0)
            {
                height = 480;
                for (const int one : {720, 960, 1200, 1440})
                    if (one * 100 <= mh * 85 && one * 4 / 3 * 100 <= mw * 85)
                        height = one;
            }
            height = std::clamp(height, 240, std::max(240, mh));
            SetWindowSize(height * 4 / 3, height);
            const Vector2 at = GetMonitorPosition(monitor);
            SetWindowPosition(static_cast<int>(at.x) + (mw - height * 4 / 3) / 2, static_cast<int>(at.y) + std::max(30, (mh - height) / 2));
        }
        if (playerSwitch("PS2X_FULLSCREEN", false))
            ToggleBorderlessWindowed();
    }
#endif
}

bool PS2Runtime::initialize(const char *title)
{
''')
sub('''        SetConfigFlags(FLAG_WINDOW_RESIZABLE);
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title);
''','''        SetConfigFlags(FLAG_WINDOW_RESIZABLE);
        (void)title;
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, "Shadow Hearts: Covenant");
        playerWindow(); // claude-release
''')
i=s.index('    Texture2D frameTex = LoadTextureFromImage(blank);\n'); e=i+len('    Texture2D frameTex = LoadTextureFromImage(blank);\n')
s=s[:e]+'''    // claude-release
    const bool smoothPicture = playerSwitch("PS2X_SMOOTH", true), tvAspect = playerSwitch("PS2X_ASPECT", true);
    if (smoothPicture)
        SetTextureFilter(frameTex, TEXTURE_FILTER_BILINEAR);
    std::fprintf(stderr, "[window] picture %s (PS2X_ASPECT), %s (PS2X_SMOOTH); F11 = full screen\\n",
                 tvAspect ? "4:3 as on a TV" : "one to one", smoothPicture ? "smooth" : "sharp");
    bool pointerHidden = false;
'''+s[e:]
sub('''        const float scale = std::min(screenWidth / srcWidth, screenHeight / srcHeight);
        const float dstWidth = srcWidth * scale;
        const float dstHeight = srcHeight * scale;
        const Rectangle srcRect{0.0f, 0.0f, srcWidth, srcHeight};
''','''        // claude-release: a TV shows 512 and 640 pixels a row equally wide
        const float shapeWidth = tvAspect ? 4.0f : srcWidth, shapeHeight = tvAspect ? 3.0f : srcHeight;
        const float scale = std::min(screenWidth / shapeWidth, screenHeight / shapeHeight);
        const float dstWidth = shapeWidth * scale;
        const float dstHeight = shapeHeight * scale;
        const float inset = smoothPicture ? 0.5f : 0.0f; // smooth: no texel from beside the picture
        const Rectangle srcRect{inset, inset, srcWidth - 2.0f * inset, srcHeight - 2.0f * inset};
''')
sub('''        DrawTexturePro(frameTex, srcRect, dstRect, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
''','''        DrawTexturePro(frameTex, srcRect, dstRect, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        // claude-release: the game's own flag for "waiting for a disc" (Stubs/CD.cpp, kDiscStateAddr)
        if (const uint8_t *ram = m_memory.getRDRAM())
        {
            uint32_t disc = 0u;
            std::memcpy(&disc, ram + 0x43FC68u, sizeof(disc));
            static double since = 0.0;
            if (disc == 0u)
                since = GetTime();
            else if (GetTime() - since > 1.0)
            {
                const char *text = "Press Ctrl+F7 to change the disc, then confirm";
                const int size = std::max(16, static_cast<int>(dstHeight / 24.0f)), w = MeasureText(text, size);
                const int x = (GetScreenWidth() - w) / 2, y = static_cast<int>(dstRect.y + dstHeight) - 2 * size;
                DrawRectangle(x - size / 2, y - size / 4, w + size, size + size / 2, Color{0, 0, 0, 200});
                DrawText(text, x, y, size, RAYWHITE);
            }
        }
''')
sub('''        panelAllowed = panelAllowed || IsKeyPressed(KEY_F1);
''','''        // claude-release: PS2X_PANEL=never keeps players out of the debug panel
        static const bool panelNever = std::getenv("PS2X_PANEL") && std::getenv("PS2X_PANEL")[0] == 'n';
        panelAllowed = !panelNever && (panelAllowed || IsKeyPressed(KEY_F1));
        if (IsKeyPressed(KEY_F11)) // claude-release
            ToggleBorderlessWindowed();
        const bool hide = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) && !g_show.panel;
        if (hide != pointerHidden)
        {
            pointerHidden = hide;
            if (hide)
                HideCursor();
            else
                ShowCursor();
        }
''')
sub('return changed || input || other || IsKeyPressed(KEY_F1) ||','return changed || input || other || IsKeyPressed(KEY_F1) || IsKeyPressed(KEY_F11) ||')
sub('''            return !(v && v[0] == '0');
        }();
        if (!showOnNew() ||''','''            return !(v && (v[0] == '0' || v[0] == 'n'));
        }();
        if (!showOnNew() ||''')
(h/'ps2_runtime_fusion.cpp').write_text(s,encoding='utf-8')
