#!/usr/bin/env python3
"""Generates opengl32.def for the wrapper: all exports of the real Mesa opengl32.dll, intercepted ones as our own
functions, and all others as forwarders to mesaogl32.<name>.

Usage: python3 -I gen-def.py <mesa-opengl32.dll> <output.def> [<alt-opengl32.dll>]
"""
import struct
import sys

# ICD driver callbacks and Win9x multiple-swap API never used by OpenGL applications;
# omitted when intersecting with alternate backends like WineMetalGL.
NICHT_WEITERLEITEN = {'DrvSwapBuffers', 'wglSwapMultipleBuffers'}

ABGEFANGEN = {
    'wglChoosePixelFormat', 'wglDescribePixelFormat', 'wglGetPixelFormat', 'wglSetPixelFormat',
    'wglCreateContext', 'wglDeleteContext', 'wglMakeCurrent', 'wglGetCurrentDC', 'wglSwapBuffers',
    'wglGetProcAddress', 'wglShareLists', 'wglUseFontOutlinesA', 'wglUseFontOutlinesW', 'glCallList', 'glCallLists',
    'glFlush', 'glFinish', 'glDrawBuffer', 'glReadBuffer', 'glCopyPixels', 'glDrawPixels', 'glLogicOp', 'glEnable', 'glDisable', 'glBegin',
    'glClear', 'glDrawArrays', 'glDrawElements', 'glRectf', 'glRectd', 'glRecti', 'glBitmap',
    'glViewport', 'glScissor', 'glGetIntegerv', 'glGetFloatv', 'glReadPixels', 'glTexImage2D', 'glTexSubImage2D',
    'glCopyTexImage2D', 'glCopyTexSubImage2D', 'glBindTexture',
    # diagnostics only (logging, behavior unchanged):
    'glGetString', 'wglCreateLayerContext', 'wglDescribeLayerPlane', 'wglSwapLayerBuffers',
    'wglRealizeLayerPalette', 'wglSetLayerPaletteEntries', 'wglGetLayerPaletteEntries',
}


def exporte(pfad):
    d = open(pfad, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    n = struct.unpack_from('<H', d, pe + 6)[0]
    opt = struct.unpack_from('<H', d, pe + 20)[0]
    magic = struct.unpack_from('<H', d, pe + 24)[0]
    dd = pe + 24 + (96 if magic == 0x10b else 112)
    exp_rva = struct.unpack_from('<I', d, dd)[0]
    secs = [struct.unpack_from('<8sIIII', d, pe + 24 + opt + 40 * i) for i in range(n)]

    def off(rva):
        for _, vs, va, rs, ra in secs:
            if va <= rva < va + max(vs, rs):
                return ra + rva - va
        raise ValueError(hex(rva))

    o = off(exp_rva)
    anz_namen, namen_rva = struct.unpack_from('<I', d, o + 24)[0], struct.unpack_from('<I', d, o + 32)[0]
    namen = []
    for i in range(anz_namen):
        p = off(struct.unpack_from('<I', d, off(namen_rva) + 4 * i)[0])
        namen.append(d[p:d.index(b'\0', p)].decode())
    return namen


def main():
    namen = exporte(sys.argv[1])
    if len(sys.argv) > 3 and sys.argv[3]:
        erlaubt = set(exporte(sys.argv[3]))
        namen = [n for n in namen if n in erlaubt or n in ABGEFANGEN]
    else:
        namen = [n for n in namen if not n.startswith('Drv') and n not in NICHT_WEITERLEITEN]
    fehlt = ABGEFANGEN - set(namen)
    if fehlt:
        sys.exit(f'opengl32 backend does not export: {sorted(fehlt)}')
    zeilen = ['LIBRARY opengl32.dll', 'EXPORTS']
    for name in namen:
        zeilen.append(f'    {name}' if name in ABGEFANGEN else f'    {name} = mesaogl32.{name}')
    open(sys.argv[2], 'w').write('\n'.join(zeilen) + '\n')
    print(f'{len(namen)} exports, {len(ABGEFANGEN)} intercepted, {len(namen) - len(ABGEFANGEN)} forwarded')


if __name__ == '__main__':
    main()
