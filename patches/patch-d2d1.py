#!/usr/bin/env python3
# Patches Wine's d2d1.dll (x86_64) for use with DXVK-macOS 1.10.3:
# d2d_wic_render_target_Release frees dxgi_inner (D2D context → Direct3D device) first and then
# dxgi_surface. DXVK 1.10 does not keep the device alive via the surface → use-after-free.
# This patch swaps the two field offsets (+0x20 ↔ +0x10) so the surface is released first,
# and removes the "Wine builtin DLL" marker so Wine loads the file from system32 as a native DLL.
#
# Supported builds: Wine Staging 11.18 (base register rdi) and d2d1 from Wine 11.21 with SVG patch
# (JustNotesa/solid-edge-wine-fixes, base register rbx). Searches for the sequence
#   mov rcx,[reg+0x30]; mov rax,[rcx]; call [rax+0x10]   (IWICBitmap_Release)
#   mov rcx,[reg+0x28]; …                                  (ID3D10Texture2D_Release)
#   mov rcx,[reg+0x20]; …                                  (IUnknown_Release dxgi_inner)
#   mov rcx,[reg+0x10]; …                                  (IDXGISurface_Release)
# with any base register (ModRM 0x48|rm, rm != rsp).
import re, sys

src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())

ruf = rb'\x48\x8b\x01\xff\x50\x10'
muster = re.compile(rb'\x48\x8b([\x48-\x4b\x4d-\x4f])\x30' + ruf +
                    rb'\x48\x8b\1\x28' + ruf +
                    rb'\x48\x8b\1\x20' + ruf +
                    rb'\x48\x8b\1\x10' + ruf)
treffer = list(muster.finditer(d))
if len(treffer) != 1:
    sys.exit(f'Byte sequence not uniquely found ({len(treffer)} matches) – unknown d2d1.dll version?')

pos = treffer[0].start()
schritt = 10                          # one group: 4 bytes "mov rcx,[reg+x]" + 6 bytes "mov rax,[rcx]; call [rax+0x10]"
d[pos + 2 * schritt + 3] = 0x10       # third release: now dxgi_surface
d[pos + 3 * schritt + 3] = 0x20       # fourth release: now dxgi_inner

marke = b'Wine builtin DLL'
i = d.find(marke)
if 0 < i < 0x100:
    d[i:i + len(marke)] = b'Patched d2d1 DLL'

open(dst, 'wb').write(d)
print(f'patched: offset {pos:#x}, base register ModRM {treffer[0].group(1)[0]:#x}')
