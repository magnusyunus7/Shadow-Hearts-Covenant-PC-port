"""patch_skip.py <in> <out>: front end: sprites that leave memory as it is (ps2x_gsSpriteDoesNothing in GS_CPU_BACKEND) are not queued"""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; s=Path(sys.argv[1]).read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
sub("void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)\n","void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)\nbool ps2x_gsSpriteDoesNothing(const GSPrimitiveBatch &batch); // claude-swboss\n")
sub("""                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f""","""                            if (c.batch.vertexCount == 0u || ps2x_gsSpriteDoesNothing(c.batch))
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f""")
Path(sys.argv[2]).write_text(s,encoding='utf-8')
