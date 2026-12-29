from pathlib import Path
import shutil,subprocess,sys
h=Path(__file__).resolve().parent; v=h.parent/'claude-swvu'; subprocess.run([sys.executable,'-I',str(v/'patch_swvu.py'),'vu_core.cpp'],check=True); shutil.copyfile(v/'vu_core.cpp',h/'vu_core_swarm.cpp')
