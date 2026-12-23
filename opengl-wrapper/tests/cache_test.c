/* Checks that the wrapper's fast paths give the same result as the plain OpenGL calls:
 *  - the depth read-back cache (MEMDC_GL_DEPTH_CACHE) after every way to change the depth buffer
 *  - the reused texture for glDrawPixels (MEMDC_GL_FAST_DRAWPIX) with state set that glDrawPixels must ignore
 * No Solid Edge needed: tests/run-cache-test.sh */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>

#define BGRA 0x80E1
#define TILE 32

/* gdi32's versions do not reach WineMetalGL; Solid Edge also uses the wgl ones */
int  WINAPI wglChoosePixelFormat(HDC, const PIXELFORMATDESCRIPTOR *);
BOOL WINAPI wglSetPixelFormat(HDC, int, const PIXELFORMATDESCRIPTOR *);

static UINT (APIENTRY *new_region)(GLenum);
static void (APIENTRY *read_region)(GLuint, GLint, GLint, GLsizei, GLsizei);
static void (APIENTRY *draw_region)(GLuint, GLint, GLint, GLsizei, GLsizei, GLint, GLint);
static void (APIENTRY *multi_draw_arrays)(GLenum, const GLint *, const GLsizei *, GLsizei);
static void (APIENTRY *multi_draw_elements)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei);
static void (APIENTRY *draw_arrays_instanced)(GLenum, GLint, GLsizei, GLsizei);
static void (APIENTRY *draw_elements_instanced)(GLenum, GLsizei, GLenum, const void *, GLsizei);
static void (APIENTRY *clear_bufferfv)(GLenum, GLint, const GLfloat *);
static void (APIENTRY *clear_bufferfi)(GLenum, GLint, GLfloat, GLint);
static int failures;

static void rectangle(float z)
{
    glBegin(GL_QUADS);
    glVertex3f(-1, -1, z); glVertex3f(1, -1, z); glVertex3f(1, 1, z); glVertex3f(-1, 1, z);
    glEnd();
}

static float read_depth(void)
{
    float d[4] = { -1 };
    glReadPixels(20, 20, 2, 2, GL_DEPTH_COMPONENT, GL_FLOAT, d);
    return d[0];
}

/* A known picture (depth 0.75), read often enough to be in the cache. */
static void start(void)
{
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    rectangle(0.5f);
    read_depth(); read_depth(); read_depth();
}

static void check_depth(const char *what, float want)
{
    float got = read_depth();
    int ok = got > want - 0.001f && got < want + 0.001f;
    failures += !ok;
    printf("%s  depth after %-34s %.3f, expected %.3f\n", ok ? "ok  " : "FAIL", what, got, want);
}

static void check_drawpixels(const char *what)
{
    static DWORD src[TILE * TILE], got[TILE * TILE];
    GLfloat pos[4];
    int i, wrong = 0;
    for (i = 0; i < TILE * TILE; i++) src[i] = 0xff000000 | ((i * 7919 + 1) & 0xffffff);
    glClear(GL_COLOR_BUFFER_BIT);
    glGetFloatv(GL_CURRENT_RASTER_POSITION, pos);
    glDrawPixels(TILE, TILE, BGRA, GL_UNSIGNED_BYTE, src);
    glReadPixels((int)pos[0], (int)pos[1], TILE, TILE, BGRA, GL_UNSIGNED_BYTE, got);
    for (i = 0; i < TILE * TILE; i++) wrong += (src[i] & 0xffffff) != (got[i] & 0xffffff);
    failures += wrong != 0;
    printf("%s  glDrawPixels, %-34s %d of %d pixels wrong\n", wrong ? "FAIL" : "ok  ", what, wrong, TILE * TILE);
}

int main(void)
{
    static const float triangle[] = { -1, -1, -0.5f, 3, -1, -0.5f, -1, 3, -0.5f };
    static const GLushort index[] = { 0, 1, 2 };
    static const GLdouble right_half[] = { 1, 0, 0, 0 };
    const void *indices = index;
    const GLint first = 0;
    const GLsizei three = 3;
    const GLfloat one = 1.0f;
    const GLubyte list_zero = 0;
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                  PFD_TYPE_RGBA, 32 };
    GLubyte stipple[128];
    HWND wnd;
    HDC dc;
    HGLRC rc;
    GLuint lists, region;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (!LoadLibraryA("winemetalgl.dll")) printf("note: winemetalgl.dll not found\n");
    wnd = CreateWindowA("STATIC", "cache_test", WS_POPUP | WS_VISIBLE, 0, 0, 400, 300, NULL, NULL, NULL, NULL);
    dc = GetDC(wnd);
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    wglSetPixelFormat(dc, wglChoosePixelFormat(dc, &pfd), &pfd);
    if (!(rc = wglCreateContext(dc)) || !wglMakeCurrent(dc, rc))
    {
        printf("FAIL  no OpenGL context\n");
        return 1;
    }
#define LOAD(var, name) var = (void *)wglGetProcAddress(name)
    LOAD(new_region, "glNewBufferRegion");
    LOAD(read_region, "glReadBufferRegion");
    LOAD(draw_region, "glDrawBufferRegion");
    LOAD(multi_draw_arrays, "glMultiDrawArrays");
    LOAD(multi_draw_elements, "glMultiDrawElements");
    LOAD(draw_arrays_instanced, "glDrawArraysInstanced");
    LOAD(draw_elements_instanced, "glDrawElementsInstanced");
    LOAD(clear_bufferfv, "glClearBufferfv");
    LOAD(clear_bufferfi, "glClearBufferfi");
#undef LOAD
    glViewport(0, 0, 200, 160);
    glEnable(GL_DEPTH_TEST);

    lists = glGenLists(2);
    glNewList(lists, GL_COMPILE);
    rectangle(-0.5f);
    glEndList();

    start(); rectangle(0); check_depth("glBegin", 0.5f);
    start(); glCallList(lists); check_depth("glCallList", 0.25f);
    start(); glListBase(lists); glCallLists(1, GL_UNSIGNED_BYTE, &list_zero); check_depth("glCallLists", 0.25f);
    start(); glDepthMask(GL_FALSE); glCallList(lists); check_depth("glCallList, depth mask off", 0.75f);
    glNewList(lists + 1, GL_COMPILE);
    glDepthMask(GL_TRUE);
    glEndList();
    start(); glDepthMask(GL_FALSE); glCallList(lists + 1); rectangle(-0.2f); check_depth("glDepthMask in a list", 0.4f);
    start(); glPushAttrib(GL_DEPTH_BUFFER_BIT); glDepthMask(GL_FALSE); glPopAttrib(); rectangle(-0.2f);
    check_depth("glPopAttrib", 0.4f);
    if (new_region && read_region && draw_region)
    {
        region = new_region(2 /* GL_KTX_Z_REGION */);
        glClear(GL_DEPTH_BUFFER_BIT); rectangle(-0.9f); read_region(region, 0, 0, 200, 160);
        start(); draw_region(region, 0, 0, 200, 160, 0, 0); check_depth("glDrawBufferRegion", 0.05f);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, triangle);
    start(); glDrawArrays(GL_TRIANGLES, 0, 3); check_depth("glDrawArrays", 0.25f);
    start(); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, index); check_depth("glDrawElements", 0.25f);
    if (multi_draw_arrays)
    { start(); multi_draw_arrays(GL_TRIANGLES, &first, &three, 1); check_depth("glMultiDrawArrays", 0.25f); }
    if (multi_draw_elements)
    { start(); multi_draw_elements(GL_TRIANGLES, &three, GL_UNSIGNED_SHORT, &indices, 1); check_depth("glMultiDrawElements", 0.25f); }
    if (draw_arrays_instanced)
    { start(); draw_arrays_instanced(GL_TRIANGLES, 0, 3, 1); check_depth("glDrawArraysInstanced", 0.25f); }
    if (draw_elements_instanced)
    { start(); draw_elements_instanced(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, index, 1); check_depth("glDrawElementsInstanced", 0.25f); }
    if (clear_bufferfv)
    { start(); clear_bufferfv(GL_DEPTH, 0, &one); check_depth("glClearBufferfv", 1.0f); }
    if (clear_bufferfi)
    { start(); clear_bufferfi(0x84F9 /* GL_DEPTH_STENCIL */, 0, 0.3f, 0); check_depth("glClearBufferfi", 0.3f); }
    glDisableClientState(GL_VERTEX_ARRAY);

    glDisable(GL_DEPTH_TEST);
    glRasterPos2f(-0.5f, -0.5f);
    check_drawpixels("plain");
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    check_drawpixels("glPolygonMode(GL_LINE)");
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    memset(stipple, 0x55, sizeof(stipple));
    glPolygonStipple(stipple);
    glEnable(GL_POLYGON_STIPPLE);
    check_drawpixels("polygon stipple");
    glDisable(GL_POLYGON_STIPPLE);
    glClipPlane(GL_CLIP_PLANE0, right_half);
    glEnable(GL_CLIP_PLANE0);
    check_drawpixels("clip plane (section view)");
    glDisable(GL_CLIP_PLANE0);

    printf("RESULT: %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    return failures != 0;
}
