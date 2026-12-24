#!/usr/bin/env python3
"""Generates opengl32.def for the wrapper: all exports of WineMetalGL's opengl32.dll,
intercepted symbols exported directly, and all others forwarded to wmgl_opengl32.<name>.

Usage: python3 -I gen-def.py <winemetalgl-opengl32.dll> <output.def>
"""
import struct
import sys

# ICD driver callbacks and Win9x multiple-swap API never used by OpenGL applications.
DO_NOT_FORWARD = {'DrvSwapBuffers', 'wglSwapMultipleBuffers'}

INTERCEPTED = {
    'wglChoosePixelFormat', 'wglDescribePixelFormat', 'wglGetPixelFormat', 'wglSetPixelFormat',
    'wglCreateContext', 'wglDeleteContext', 'wglMakeCurrent', 'wglGetCurrentDC', 'wglSwapBuffers',
    'wglGetProcAddress', 'wglShareLists', 'wglUseFontOutlinesA', 'wglUseFontOutlinesW', 'glCallList', 'glCallLists',
    'glFlush', 'glFinish', 'glDrawBuffer', 'glReadBuffer', 'glCopyPixels', 'glDrawPixels', 'glLogicOp', 'glEnable', 'glDisable', 'glBegin',
    'glNewList', 'glEndList', 'glPushAttrib', 'glPopAttrib', 'glPopClientAttrib',
    'glClear', 'glDrawArrays', 'glDrawElements', 'glRectf', 'glRectd', 'glRecti', 'glBitmap',
    'glViewport', 'glScissor', 'glGetIntegerv', 'glGetFloatv', 'glReadPixels', 'glTexImage2D', 'glTexSubImage2D',
    'glCopyTexImage2D', 'glCopyTexSubImage2D', 'glBindTexture', 'glDeleteTextures',
    'glColorMask', 'glDepthMask', 'glStencilMask',
    # diagnostics / pass-through hooks
    'glGetString', 'wglCreateLayerContext', 'wglDescribeLayerPlane', 'wglSwapLayerBuffers',
    'wglRealizeLayerPalette', 'wglSetLayerPaletteEntries', 'wglGetLayerPaletteEntries',
}


def read_exports(path):
    data = open(path, 'rb').read()
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    num_sections = struct.unpack_from('<H', data, pe + 6)[0]
    opt_size = struct.unpack_from('<H', data, pe + 20)[0]
    magic = struct.unpack_from('<H', data, pe + 24)[0]
    dd = pe + 24 + (96 if magic == 0x10b else 112)
    exp_rva = struct.unpack_from('<I', data, dd)[0]
    secs = [struct.unpack_from('<8sIIII', data, pe + 24 + opt_size + 40 * i) for i in range(num_sections)]

    def rva_to_off(rva):
        for _, vs, va, rs, ra in secs:
            if va <= rva < va + max(vs, rs):
                return ra + rva - va
        raise ValueError(hex(rva))

    off = rva_to_off(exp_rva)
    num_names = struct.unpack_from('<I', data, off + 24)[0]
    names_rva = struct.unpack_from('<I', data, off + 32)[0]
    names = []
    for i in range(num_names):
        p = rva_to_off(struct.unpack_from('<I', data, rva_to_off(names_rva) + 4 * i)[0])
        names.append(data[p:data.index(b'\0', p)].decode())
    return names


def main():
    if len(sys.argv) < 3:
        sys.exit('Usage: python3 -I gen-def.py <winemetalgl-opengl32.dll> <output.def>')
    names = read_exports(sys.argv[1])
    names = [n for n in names if not n.startswith('Drv') and n not in DO_NOT_FORWARD]
    missing = INTERCEPTED - set(names)
    if missing:
        sys.exit(f'opengl32 backend does not export: {sorted(missing)}')
    lines = ['LIBRARY opengl32.dll', 'EXPORTS']
    for name in names:
        lines.append(f'    {name}' if name in INTERCEPTED else f'    {name} = wmgl_opengl32.{name}')
    open(sys.argv[2], 'w').write('\n'.join(lines) + '\n')
    print(f'{len(names)} exports, {len(INTERCEPTED)} intercepted, {len(names) - len(INTERCEPTED)} forwarded')


if __name__ == '__main__':
    main()
