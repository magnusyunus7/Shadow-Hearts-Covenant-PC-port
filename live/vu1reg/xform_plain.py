# xform_plain.py <in.cpp> <out.cpp>: plain upper ops through the inline SIMD plainV.
import sys
s = open(sys.argv[1], encoding='utf-8').read()
n = s.count('vu1aot::plainT<')
s = s.replace('vu1aot::plainT<', 'vu1aot::plainV<')
open(sys.argv[2], 'w', encoding='utf-8').write(s)
print('plain ops', n)
