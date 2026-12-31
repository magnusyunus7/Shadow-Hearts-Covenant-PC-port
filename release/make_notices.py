# Writes THIRD-PARTY-NOTICES.txt from the licence texts in release/licenses and in the sources the program is built from.
import re,io,os
H=os.path.dirname(os.path.abspath(__file__))
# py release/make_notices.py out/deps   (run it again when a library changes; the texts in licenses/ are copies from the projects themselves)
import sys; D=sys.argv[1].rstrip('/')+'/'; X=D+'raylib/src/external/'
def rd(p):
    t=open(p,encoding='utf-8',errors='strict').read().replace('\r\n','\n')
    return '\n'.join(l.rstrip() for l in t.split('\n')).strip('\n')
web=lambda n: rd(H+'/licenses/web/'+n); loc=lambda n: rd(H+'/licenses/local/'+n)
def part(p,a,b):
    t=rd(p); i=t.index(a); j=t.index(b,i)+len(b); return t[i:j]
def strip(t,rx): return '\n'.join(re.sub(rx,'',l).rstrip() for l in t.split('\n')).strip('\n')
out=[];toc=[]
def sec(name,where,lic,text=None):
    n=len(toc)+1; toc.append('%2d. %-46s %s'%(n,name,lic))
    out.append('='*78+'\n%d. %s\n'%(n,name)+'='*78+'\n'+where.strip()+'\nLicence: '+lic+'\n'+(('\n'+text+'\n') if text else ''))
MIT=rd(D+'imgui/LICENSE.txt'); MITBODY=MIT[MIT.index('Permission is hereby'):]
fft=web('ffmpeg-LICENSE.md')

sec('PS2Recomp (ps2xRuntime, ps2xIOP)','''Built into the program, changed by this project.
Origin: https://github.com/ran-j/PS2Recomp, commit e5636981a1c9de368f6b71e819c3dc188dfedbf4.
Changes and further sources: https://github.com/magnusyunus7/Shadow-Hearts-Covenant-PC-port
The full text of the GNU General Public License, version 3, is in appendix A.
PS2Recomp's README names PCSX2 as a reference for its runtime.''','GNU GPL version 3')
sec('FFmpeg n7.1 (libavcodec, libavutil, libswscale, libswresample)','''Files: avcodec-61.dll, avutil-59.dll, swscale-8.dll, swresample-5.dll (separate, replaceable DLLs).
This program uses libraries from the FFmpeg project (https://ffmpeg.org) under the LGPL version 2.1.
Source: https://github.com/FFmpeg/FFmpeg, tag n7.1, commit b08d7969c550a804a59511c7b83f2dd8cc0499b8.
Unmodified binaries of the package ffmpeg-n7.1-241205-lgpl-amd64-shared.zip, built with
https://github.com/System233/ffmpeg-msvc-prebuilt (tag n7.1-241205), which adds one include line
to libavfilter/textutils.c (libavfilter is not shipped here).
Configuration: --toolchain=msvc --arch=amd64 --enable-shared --enable-zlib --enable-libfreetype
--enable-libharfbuzz --enable-libass --enable-sdl --enable-libjxl --enable-libvpx --enable-libwebp
(no --enable-gpl, no --enable-version3, no --enable-nonfree).
The full text of the GNU Lesser General Public License, version 2.1, is in appendix B.
This software is based in part on the work of the Independent JPEG Group.''','GNU LGPL version 2.1 or later',
 'From FFmpeg\'s LICENSE.md:\n\n'+fft[:fft.index('Some optional parts')].strip()+'\n\n'+part(H+'/licenses/web/ffmpeg-LICENSE.md','There are a handful','those three files in the documentation.')
 +'\n\nNotice of libavcodec/jfdctfst.c (jfdctint_template.c and jrevdct.c carry the same terms):\n\n'+strip(part(H+'/licenses/web/jfdctfst.c','This file is part','assumed by the product vendor.'),r'^ \* ?'))
sec('NVIDIA codec headers 12.2.72.0','''Compiled into avcodec-61.dll and avutil-59.dll. https://github.com/FFmpeg/nv-codec-headers''','MIT',strip(part(H+'/licenses/web/ffnvcodec-nvEncodeAPI.h','Copyright (c)','OTHER DEALINGS IN THE SOFTWARE.'),r'^ \* ?'))
sec('libvpx 1.15.0','''Built into avcodec-61.dll. https://chromium.googlesource.com/webm/libvpx''','BSD 3-clause, with patent grant',web('libvpx-LICENSE')+'\n\n'+web('libvpx-PATENTS'))
sec('libwebp 1.4.0','''Files: libwebp.dll, libwebpmux.dll, libsharpyuv.dll. https://chromium.googlesource.com/webm/libwebp''','BSD 3-clause, with patent grant',web('libwebp-COPYING')+'\n\n'+web('libwebp-PATENTS'))
sec('libjxl 0.12.0 (development version)','''Files: jxl.dll, jxl_cms.dll, jxl_threads.dll. https://github.com/libjxl/libjxl,
commit 538c140df1e5390ce51b90a81058c53ca5af5aad''','BSD 3-clause, with patent grant',web('libjxl-LICENSE')+'\n\n'+web('libjxl-PATENTS'))
sec('Highway 1.2.0','''Built into jxl.dll and jxl_cms.dll. https://github.com/google/highway
Offered under the Apache License 2.0 or BSD 3-clause; used here under BSD 3-clause.''','BSD 3-clause',web('highway-LICENSE-BSD3'))
sec('skcms','''Built into jxl_cms.dll. https://skia.googlesource.com/skcms, commit 42030a771244ba67f86b1c1c76a6493f873c5f91''','BSD 3-clause',strip(web('skcms-LICENSE'),r'^// ?'))
sec('Brotli @BROTLI@','''Files: brotlicommon.dll, brotlidec.dll, brotlienc.dll. https://github.com/google/brotli''','MIT',loc('brotli-LICENSE'))
sec('zlib 1.3.1','''File: zlib1.dll. https://zlib.net (build files changed by the package named under FFmpeg)''','zlib',loc('zlib-LICENSE'))
sec('raylib 5.5','''Built into the program. https://github.com/raysan5/raylib, commit c1ab645ca298a2801097931d1079b10ff7eb9df8
Also covers rl_gputex.h (Copyright (c) 2013-2022 Ramon Santamaria).''','zlib',rd(D+'raylib/LICENSE'))
sec('GLFW 3.4','''Built into the program (part of raylib). https://www.glfw.org''','zlib',rd(X+'glfw/LICENSE.md'))
sec('SDL_GameControllerDB / SDL controller mappings','''Table inside GLFW (mappings.h). https://github.com/gabomdq/SDL_GameControllerDB''','zlib',strip(part(X+'glfw/src/mappings.h.in','// Copyright (C) 1997-2013 Sam','from any source distribution.') if 'from any source distribution.' in rd(X+'glfw/src/mappings.h.in')[rd(X+'glfw/src/mappings.h.in').index('// Copyright (C) 1997-2013'):] else part(X+'glfw/src/mappings.h.in','// Copyright (C) 1997-2013 Sam','source distribution.'),r'^// ?'))
sec('miniaudio 0.11.21, dr_wav 0.13.16, dr_mp3 0.6.39','''Built into the program (part of raylib). https://miniaud.io, https://github.com/mackron/dr_libs
Offered as public domain or MIT No Attribution.''','MIT No Attribution',part(X+'miniaudio.h','Copyright 2023 David Reid','OTHER DEALINGS IN THE\nSOFTWARE.'))
sec('stb libraries','''Built into the program (part of raylib and Dear ImGui): stb_image, stb_image_write, stb_image_resize2,
stb_truetype, stb_rect_pack, stb_perlin, stb_vorbis, stb_textedit. https://github.com/nothings/stb
Offered as public domain or MIT.''','MIT',part(X+'stb_image.h','Copyright (c) 2017 Sean Barrett','SOFTWARE.'))
sec('msf_gif 2.2','Built into the program (part of raylib). https://github.com/notnullnotvoid/msf_gif','MIT',part(X+'msf_gif.h','Copyright (c) 2021 Miles Fogle','SOFTWARE.'))
sec('sinfl, sdefl','Built into the program (part of raylib). https://github.com/vurtun/lib','MIT',part(X+'sinfl.h','Copyright (c) 2020-2023','SOFTWARE.'))
sec('QOA and QOI','''Built into the program (part of raylib): qoa.h, qoaplay.c, qoi.h. https://phoboslab.org''','MIT','Copyright (c) 2023, Dominic Szablewski - https://phoboslab.org (qoa.h, qoaplay.c)\nCopyright (c) 2021, Dominic Szablewski - https://phoboslab.org (qoi.h)\n\n'+MITBODY)
sec('dirent for Windows','Built into the program (part of raylib).','permission notice',strip(part(X+'dirent.h','    Copyright Kevlin Henney','implied warranty.'),r'^    '))
sec('jar_xm (libxm), jar_mod, rprand, glad','''Built into the program (part of raylib). jar_xm: Romain "Artefact2" Dalmaso, Dan Spencer, Joshua Reisenauer,
WTFPL version 2, no warranty. jar_mod: Joshua Reisenauer, public domain. rprand: Ramon Santamaria, public domain (CC0).
glad: generated OpenGL loader (https://glad.sh), generator by David Herberth.''','no conditions / public domain')
sec('Dear ImGui 1.92.7 (docking)','Built into the program. https://github.com/ocornut/imgui','MIT',MIT)
sec('ProggyClean and ProggyForever fonts','Built into the program (part of Dear ImGui).','MIT','Copyright (c) 2004, 2005 Tristan Grimmer (ProggyClean)\nCopyright (c) 2026 Disco Hello, Copyright (c) 2019,2023 Tristan Grimmer (ProggyForever)\n\n'+MITBODY)
sec('rlImGui (tag Raylib_5_5)','Built into the program. https://github.com/raylib-extras/rlImGui','zlib',rd(D+'rlimgui/LICENSE'))
fa=web('openfont-OFL.txt')
sec('Font Awesome Free 6 (solid font)','Built into the program (part of rlImGui). https://fontawesome.com\nCopyright (c) Font Awesome','SIL Open Font License 1.1',fa[:].strip())
sec('Vulkan headers 1.2.198','''Used to build the program. https://github.com/KhronosGroup/Vulkan-Headers
Copyright 2015-2021 The Khronos Group Inc. vulkan-1.dll is part of the graphics driver and is not shipped.''','Apache License 2.0 (text: https://www.apache.org/licenses/LICENSE-2.0, appendix C)')
br=open(H+'/brotli-version.txt').read().strip()
head='''THIRD-PARTY NOTICES

This program contains, or is shipped with, the software listed below. Each part stays under its own
licence. The program as a whole is under the GNU General Public License, version 3, because it is
based on PS2Recomp. It comes with ABSOLUTELY NO WARRANTY.

Shadow Hearts: Covenant is the property of its respective owners. This project is not affiliated with
or endorsed by them, and none of the licences below gives any right to the game itself.

'''
txt=head+'\n'.join(toc)+'\n A. GNU General Public License, version 3\n B. GNU Lesser General Public License, version 2.1\n C. Apache License, version 2.0\n\n'+'\n\n'.join(out)
for a,t,f in(('A','GNU GENERAL PUBLIC LICENSE, VERSION 3','gpl-3.0.txt'),('B','GNU LESSER GENERAL PUBLIC LICENSE, VERSION 2.1','ffmpeg-COPYING.LGPLv2.1'),('C','APACHE LICENSE, VERSION 2.0','highway-LICENSE')):
    txt+='\n\n'+'='*78+'\nAppendix %s. %s\n'%(a,t)+'='*78+'\n\n'+web(f)
txt=txt.replace('@BROTLI@',br)
open(H+'/THIRD-PARTY-NOTICES.txt','w',encoding='utf-8',newline='\r\n').write(txt+'\n')
print(len(txt),'\n'.join(toc))
