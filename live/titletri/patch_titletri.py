# Writes this folder's GS_CPU_BACKEND.cpp: claude-gstitle's plus
#  * fast samplers for 4-bit palette-in-alpha textures (PSMT4HH = kind 5, PSMT4HL = kind 6) in
#    fastras::Sampler, so the title screen's rotating emblem layers (T4HH triangles) no longer
#    call the out-of-line GSCpuBackend::SampleTexture per pixel. Same reads as SampleTexture's
#    inline palette path: the byte at pixel*4+3 (high or low nibble) through the palette cache.
#  * a force-inlined clampU8 inside the fastras namespaces (MSVC kept GSInternal::clampU8 out of
#    line: 4.5% of the GS helpers' time on the title screen).
# PS2X_GS_T4_FAST=0 sends T4HH/T4HL back to SampleTexture.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gstitle' / 'GS_CPU_BACKEND.cpp').read_text()


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


# 1. Force-inlined clampU8 at the top of the first two fastras blocks (unqualified calls inside
#    fastras then find it before GSInternal::clampU8; same arithmetic).
clamp = '''namespace fastras
{
    [[msvc::forceinline]] inline uint8_t clampU8(int v)
    {
        return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
'''
first = src.index('namespace fastras\n{\n')
src = src[:first] + clamp + src[first + len('namespace fastras\n{\n'):]

# 2. The T4 switch next to titleFast().
sub('''    inline bool titleFast()
    {
        return g_titleFast;
    }
''', '''    inline bool titleFast()
    {
        return g_titleFast;
    }

    // claude-titletri: fast T4HH/T4HL sampling (PS2X_GS_T4_FAST=0 turns it off).
    inline const bool g_t4Fast = []
    {
        const char *v = std::getenv("PS2X_GS_T4_FAST");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-t4] fast T4HH/T4HL sampling %s\\n", enabled ? "on" : "off (PS2X_GS_T4_FAST=0)");
        return enabled;
    }();
''')

# 3. Sampler::point for kinds 5 (T4HH) and 6 (T4HL).
sub('''            if constexpr (kTex == 2)
                return palette(*bytes((pixel * 4u + 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u)));
''', '''            if constexpr (kTex == 2)
                return palette(*bytes((pixel * 4u + 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u)));
            else if constexpr (kTex == 5 || kTex == 6)
            {
                const uint8_t hi = *bytes((pixel * 4u + 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u));
                return palette(static_cast<uint8_t>(kTex == 5 ? (hi >> 4) : (hi & 0x0Fu)));
            }
''')

# 4. dispatch and textureKind.
sub('''            case 4: f(fbTag, zTag, std::integral_constant<int, 4>{}); break;
''', '''            case 4: f(fbTag, zTag, std::integral_constant<int, 4>{}); break;
            case 5: f(fbTag, zTag, std::integral_constant<int, 5>{}); break;
            case 6: f(fbTag, zTag, std::integral_constant<int, 6>{}); break;
''')
sub('''        const uint8_t psm = state.context.tex0.psm;
        return psm == GS_PSM_T8H ? 2 : psm == GS_PSM_CT32 ? 3 : psm == GS_PSM_CT24 ? 4 : 1;''',
    '''        const uint8_t psm = state.context.tex0.psm;
        if (g_t4Fast && psm == GS_PSM_T4HH)
            return 5;
        if (g_t4Fast && psm == GS_PSM_T4HL)
            return 6;
        return psm == GS_PSM_T8H ? 2 : psm == GS_PSM_CT32 ? 3 : psm == GS_PSM_CT24 ? 4 : 1;''')
sub('''    // frame/Z formats and texture kind (0 none, 1 SampleTexture, 2 T8H, 3 CT32, 4 CT24).''',
    '''    // frame/Z formats and texture kind (0 none, 1 SampleTexture, 2 T8H, 3 CT32, 4 CT24,
    // 5 T4HH, 6 T4HL).''')

(here / 'GS_CPU_BACKEND.cpp').write_text(src)
print('wrote', here / 'GS_CPU_BACKEND.cpp')
