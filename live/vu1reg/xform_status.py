# xform_status.py <in.cpp> <out.cpp>: status register kept in a local (see commitStatusL).
import re, sys
s = open(sys.argv[1], encoding='utf-8').read()
n0 = s.count('  uint64_t cyc = c.cycle;\n')
s = s.replace('  uint64_t cyc = c.cycle;\n', '  uint64_t cyc = c.cycle;\n  uint32_t stl = c.st->status;\n')
s, a = re.subn(r'vu1aot::commitStatus\(c, (\d+)\);', r'vu1aot::commitStatusL(c, stl, \1);', s)
s, b = re.subn(r'vu1aot::commitSticky\(c, (\d+)\);', r'vu1aot::commitStickyL(c, stl, \1);', s)
s, q = re.subn(r'vu1aot::commitQ\(c\);', r'vu1aot::commitQL(c, stl);', s)
print('functions', n0, 'status', a, 'sticky', b, 'q', q)
open(sys.argv[2], 'w', encoding='utf-8').write(s)
