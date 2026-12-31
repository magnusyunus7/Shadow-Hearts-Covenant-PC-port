"""run.cmd build.py: drawguard.obj and the offline test. Links nothing in the game folder."""
from pathlib import Path
import subprocess
here = Path(__file__).resolve().parent
rt = Path('C:/shc/port/ps2xRuntime'); build = Path('C:/shc/port/out/dbg')
subprocess.run(['cl', '/nologo', '/c', '/O2', '/W3', '/MD', '/EHsc', '/std:c++20', '/DNOMINMAX', '/I' + str(rt / 'include'), '/I' + str(rt / 'src' / 'lib' / 'Kernel'),
                '/I' + str(Path('C:/shc/port/ps2xIOP/include')), '/I' + str(build / '_deps' / 'raylib-src' / 'src'),
                '/I' + str(build / 'ThirdParty/ffmpeg-prefix/src/ffmpeg_external/include'), 'drawguard.cpp'], cwd=here, check=True)
subprocess.run(['cl', '/nologo', '/O2', '/W3', '/EHsc', '/std:c++20', 'test.cpp', '/Fe:test.exe', '/link', '/INCREMENTAL:NO'], cwd=here, check=True)
