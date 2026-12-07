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

        void applyPendingDiscSwap()
        {
            static bool haveDisc1 = false;
            static std::filesystem::path disc1Image, disc1Root;
            static int current = 1;
            const int want = discSwapTake();
            if (want == 0 || want == current)
                return;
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
        f'    void {name}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)\n    {{\n        applyPendingDiscSwap();\n')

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
