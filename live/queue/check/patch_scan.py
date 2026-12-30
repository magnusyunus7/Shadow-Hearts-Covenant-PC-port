"""patch_scan.py: GS_FRONTEND_frontq.cpp -> scan/GS_FRONTEND_scan.cpp: the GS thread classifies every draw (scan.inc) and draws nothing"""
import os
t=open('GS_FRONTEND_frontq.cpp',encoding='utf-8',newline='').read().replace('\r\n','\n')
def rep(a,b,n=1):
    global t
    assert t.count(a)==n,(t.count(a),a); t=t.replace(a,b)
rep("        void workerLoopAsync()\n        {\n",open('scan.inc').read()+"        void workerLoopAsync()\n        {\n")
i=t.index("        void workerLoopAsync()\n        {\n"); a="                        if (c.kind == Kind::Submit)\n                        {\n"; j=t.index(a,i)
t=t[:j]+"                        // gsscan\n                        if (c.kind != Kind::Submit)\n                        {\n                            if (c.kind == Kind::TextureFlush || (c.kind == Kind::LoadClut && clutLoads(c.tex0)))\n                                m_scanDirtyCache = false;\n                            ++executed;\n                            continue;\n                        }\n                        if (c.batch.vertexCount != 0u)\n                            scanDraw(c.batch);\n                        ++executed;\n                        continue;\n"+t[j:]
t="#include <map>\n#include <string>\n#include <climits>\n#include <cstdio>\n"+t+"\nvoid ps2x_scanReport(const char *name)\n{\n    if (GSThreadedBackend *b = GSThreadedBackend::s_active.load())\n        b->scanReport(name);\n}\n"
os.makedirs('scan',exist_ok=True); open('scan/GS_FRONTEND_scan.cpp','w',encoding='utf-8',newline='\n').write(t)
