#!/usr/bin/env python3
# Patches Mesa's libgallium_wgl.dll (mesa-dist-win 26.2.4 x64, msvc): DrvSetPixelFormat returns FALSE on a
# second SetPixelFormat call on the same window (Mesa: "SetPixelFormat must be called only once",
# except for pbuffers). Wine's gdi32 forwards SetPixelFormat unfiltered to the loaded opengl32; Solid Edge
# calls it multiple times → context missing ("called without a rendering context"). Windows returns TRUE here.
# Patch: "xor esi,esi; cmp ebx,1; sete sil; mov eax,esi" → "mov eax,1" + NOPs (always return TRUE).
import sys

src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
alt = bytes.fromhex('8b5844488bc8ff15') 
code = bytes.fromhex('33f683fb01400f94c68bc6')
neu = bytes.fromhex('b801000000' '909090909090')
treffer = [i for i in range(len(d)) if d.startswith(code, i) and d[i - 12:i - 4] == alt]
if len(treffer) != 1:
    sys.exit(f'Byte sequence not uniquely found ({len(treffer)} matches) – different Mesa version?')
d[treffer[0]:treffer[0] + len(code)] = neu
open(dst, 'wb').write(d)
print(f'patched: offset {treffer[0]:#x}')
