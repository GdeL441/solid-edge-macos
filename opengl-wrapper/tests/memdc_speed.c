/* Speed and correctness of drawing OpenGL into a Draft-sized memory DC (2966x1337, 16 MB).
 * Each update does what a dimension preview does: GDI changes a line, OpenGL draws on top, the result goes back to the
 * bitmap. Prints ms per update and checks every pixel. No Solid Edge needed: tests/run-memdc-speed.sh */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>

#define W 2966
#define H 1337
#define UPDATES 60

/* gdi32's versions reject bitmap formats under Wine; Solid Edge also uses the wgl ones */
int  WINAPI wglChoosePixelFormat(HDC, const PIXELFORMATDESCRIPTOR *);
BOOL WINAPI wglSetPixelFormat(HDC, int, const PIXELFORMATDESCRIPTOR *);

static double now_ms(void)
{
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}

static int cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int main(void)
{
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), W, H, 1, 32, BI_RGB } };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL, PFD_TYPE_RGBA, 32 };
    DWORD *px, *want;
    double ms[UPDATES], total = 0;
    int i, x, y, k, wrong = 0;
    HMODULE wmgl = LoadLibraryA("winemetalgl.dll");   /* the wrapper checks for it to recognise WineMetalGL */
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    HGLRC rc;

    if (!wmgl) printf("note: winemetalgl.dll not found\n");
    pfd.cDepthBits = 24;
    SelectObject(dc, bm);
    wglSetPixelFormat(dc, wglChoosePixelFormat(dc, &pfd), &pfd);
    if (!(rc = wglCreateContext(dc)))
    {
        printf("FAIL: no OpenGL on a memory DC (is the wrapper opengl32.dll in use?)\n");
        return 1;
    }
    want = malloc((size_t)W * H * 4);
    for (k = 0; k < W * H; k++) want[k] = px[k] = ((unsigned)k * 2654435761u >> 8) & 0xffffff;

    for (i = 0; i < UPDATES; i++)
    {
        double t0;
        int gx = 40 + i * 20, gy = 100 + i * 10;
        GdiFlush();
        for (y = 0; y < H; y++) px[y * W + i] = want[y * W + i] = 0x00ffffff - i;   /* thin vertical GDI line */
        t0 = now_ms();
        wglMakeCurrent(dc, rc);
        glViewport(0, 0, W, H);
        glEnable(GL_SCISSOR_TEST);
        glScissor(gx + 60, gy, 30, 20);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glFlush();
        wglMakeCurrent(NULL, NULL);
        ms[i] = now_ms() - t0;
        for (y = gy; y < gy + 20; y++) for (x = gx + 60; x < gx + 90; x++) want[y * W + x] = 0xff0000;
        if (i == 0 || i == UPDATES - 1)
            for (k = 0; k < W * H; k++) wrong += (px[k] & 0xffffff) != want[k];
    }
    for (i = 10; i < UPDATES; i++) total += ms[i];
    printf("first update %.1f ms, then average %.1f ms", ms[0], total / (UPDATES - 10));
    qsort(ms + 10, UPDATES - 10, sizeof(ms[0]), cmp);
    printf(", median %.1f ms, slowest %.1f ms; wrong pixels: %d%s\n", ms[10 + (UPDATES - 10) / 2], ms[UPDATES - 1],
           wrong, wrong ? "  FAIL" : "");
    fflush(stdout);
    wglDeleteContext(rc);
    return wrong != 0;
}
