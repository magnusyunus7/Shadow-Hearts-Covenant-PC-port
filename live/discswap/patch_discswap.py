# Makes this folder's CD.cpp from the runtime's Kernel/Stubs/CD.cpp: disc changes. The executable
# and the FIELD/BATTLE/OPENING overlays are byte-identical on both discs; only SYSTEM.CNF (boot file
# name, which the game reads to tell the discs apart), PKFINFO.TBL and LSD.PKB differ. The port read
# one disc image and folder for the whole run, so the game could never see disc 2.
# applyPendingDiscSwap() runs first in sceCdInit/Read/SearchFile/Status/DiskReady (game thread):
# when discswap_win.cpp has a request it points the CD image and folder at the other disc and
# clears this file's cached file -> sector table (it would keep serving disc 1's SYSTEM.CNF).
# Disc 2 paths: PS2X_CD_IMAGE_2 / PS2X_CD_ROOT_2, else the disc 1 paths with "Disc 1" -> "Disc 2"
# and "disc1" -> "disc2".
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/Stubs/CD.cpp').read_text()


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:60], src.count(old))
    src = src.replace(old, new)


sub('#include "runtime/ee_scheduler.h"\n', '''#include "runtime/ee_scheduler.h"

// claude-discswap (discswap_win.cpp)
int discSwapTake();
void discSwapSetCurrent(int disc);
''')

helper = '''namespace ps2_stubs
{
    namespace
    {
        // claude-discswap
        std::string replaceAll(std::string s, const std::string &from, const std::string &to)
        {
            for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size()))
                s.replace(p, from.size(), to);
            return s;
        }

        // The game's disc state (gp-0x7D88 = 0x43FC68): 0 in normal play (boot, save load, field);
        // SSHSys::DiskChange (0x3eea10 -> 0x228850) sets 3 while it asks for a disc. A change
        // under a running game would make it read the wrong sectors: its file table (PKFINFO.TBL)
        // gives disc 1 positions, which differ on disc 2 (a forced test change at the title made
        // the save load jump into an overlay that was never loaded). So Ctrl+F7 is only taken
        // while that state is not 0; forced requests (start disc, tests) do not wait.
        constexpr uint32_t kDiscStateAddr = 0x43FC68u;

        void applyPendingDiscSwap(uint8_t *rdram)
        {
            static bool haveDisc1 = false;
            static std::filesystem::path disc1Image, disc1Root;
            static int current = 1;
            const int request = discSwapTake();
            const int want = request & 0xFF;
            if (want == 0 || want == current)
                return;
            if ((request & 0x100) == 0)
            {
                uint32_t state = 0;
                if (rdram)
                    std::memcpy(&state, rdram + kDiscStateAddr, sizeof(state));
                if (state == 0)
                {
                    std::fprintf(stderr, "[disc] ignored: the game is not asking for a disc (change discs only at its disc prompt)\\n");
                    return;
                }
                std::fprintf(stderr, "[disc] the game is asking for a disc (state %u)\\n", state);
            }
            const PS2Runtime::IoPaths &now = PS2Runtime::getIoPaths();
            if (!haveDisc1)
            {
                disc1Image = now.cdImage;
                disc1Root = now.cdRoot;
                haveDisc1 = true;
            }
            std::filesystem::path image = disc1Image, root = disc1Root;
            if (want == 2)
            {
                const char *ei = std::getenv("PS2X_CD_IMAGE_2");
                const char *er = std::getenv("PS2X_CD_ROOT_2");
                image = (ei && *ei) ? std::filesystem::path(ei) : std::filesystem::path(replaceAll(disc1Image.string(), "Disc 1", "Disc 2"));
                root = (er && *er) ? std::filesystem::path(er) : std::filesystem::path(replaceAll(disc1Root.string(), "disc1", "disc2"));
            }
            std::error_code ec;
            if ((!image.empty() && !std::filesystem::exists(image, ec)) || (!root.empty() && !std::filesystem::exists(root, ec)))
            {
                std::fprintf(stderr, "[disc] disc %d not found (image %s, folder %s): set PS2X_CD_IMAGE_2 / PS2X_CD_ROOT_2\\n",
                             want, image.string().c_str(), root.string().c_str());
                return;
            }
            PS2Runtime::IoPaths paths = now;
            paths.cdImage = image;
            paths.cdRoot = root;
            PS2Runtime::setIoPaths(paths);
            g_cdFilesByKey.clear();
            g_cdLeafIndex.clear();
            g_cdLoosePathIndex.clear();
            g_cdLeafIndexBuilt = false;
            g_cdImageSizeValid = false;
            current = want;
            discSwapSetCurrent(want);
            std::fprintf(stderr, "[disc] now disc %d: image %s, folder %s\\n", want, image.string().c_str(), root.string().c_str());
        }
    }
'''
sub('namespace ps2_stubs\n{\n', helper)

for name in ('sceCdRead', 'sceCdDiskReady', 'sceCdInit', 'sceCdSearchFile', 'sceCdStatus'):
    sub(f'    void {name}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)\n    {{\n',
        f'    void {name}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)\n    {{\n        applyPendingDiscSwap(rdram);\n')

(here / 'CD.cpp').write_text(src)
print('wrote', here / 'CD.cpp')

# IOP CD module (copy of claude-gtlite's IOP source tree, the one the builds link): it opened the
# disc image once and kept the handle, so IOP-side reads would stay on disc 1 after a change.
# Reopen when the image path changes (and drop the per-file handles and directory cache with it).
import shutil
src_tree = here / 'src'
if src_tree.exists():
    shutil.rmtree(src_tree)
shutil.copytree(here.parent / 'claude-gtlite' / 'src', src_tree)
cdvd = src_tree / 'emulator' / 'imports' / 'iop_cdvd.cpp'
text = cdvd.read_text()
old_open = '''                if (imageHandle == 0u)
                    imageHandle = host.openHostFile(imagePath);'''
new_open = '''                if (imageHandle != 0u && imagePath != imageHandlePath)
                {
                    // claude-discswap: disc changed
                    closeFiles();
                    nodes.clear();
                    metadataSectors.clear();
                    virtualIsoBuilt = false;
                    virtualIsoValid = false;
                }
                if (imageHandle == 0u)
                {
                    imageHandle = host.openHostFile(imagePath);
                    imageHandlePath = imagePath;
                }'''
assert text.count(old_open) == 1
text = text.replace(old_open, new_open)
old_member = '''        uint64_t imageHandle = 0u;
        bool virtualIsoBuilt = false;'''
assert text.count(old_member) == 1
text = text.replace(old_member, '''        uint64_t imageHandle = 0u;
        std::string imageHandlePath; // claude-discswap
        bool virtualIsoBuilt = false;''')
cdvd.write_text(text)
print('wrote', cdvd)

# The game does not always read the disc through the EE CD calls (in town it made none while the user
# pressed Ctrl+F7, so the change waited forever). Also apply a pending change on every pad read (game
# thread, every frame): CD.cpp exports discSwapPoll(), this folder's Pad.cpp (claude-rumble's patched
# copy) calls it in scePadRead.
cd_text = (here / 'CD.cpp').read_text()
anchor = '''            discSwapSetCurrent(want);
'''
anchor = cd_text[cd_text.index(anchor):]
anchor = anchor[:anchor.index('\n    }\n') + len('\n    }\n')]
assert cd_text.count(anchor) == 1
cd_text = cd_text.replace(anchor, anchor + '''
    void discSwapPoll(uint8_t *rdram)
    {
        applyPendingDiscSwap(rdram);
    }
''')
(here / 'CD.cpp').write_text(cd_text)

pad = (here.parent / 'claude-rumble' / 'Pad.cpp').read_text()
old = '''        if (port == 0)
            rumblePadAlive();
'''
assert pad.count(old) == 1
pad = pad.replace(old, '''        if (port == 0)
        {
            rumblePadAlive();
            discSwapPoll(rdram); // claude-discswap
        }
''')
old_decl = '''namespace ps2_stubs
{
'''
assert pad.count(old_decl) == 1
pad = pad.replace(old_decl, old_decl + '''    void discSwapPoll(uint8_t *rdram); // claude-discswap (CD.cpp)
''')
(here / 'Pad.cpp').write_text(pad)
print('wrote', here / 'Pad.cpp')
