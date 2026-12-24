/* Checks that the wrapper's fast paths give the same result as the plain OpenGL calls:
 *  - the depth read-back cache (MEMDC_GL_DEPTH_CACHE) after every way to change the depth buffer
 *  - depth copied into the window right after a present, as Solid Edge does before it draws a selection
 *  - depth drawn in the window itself, which must still be there after a present, for a selection drawn on the shown picture
 *  - an anti-aliased framebuffer read back as Solid Edge does for the preview it saves in a file
 *  - a new window that nothing was drawn in yet
 *  - a new window presented again without drawing, as Solid Edge does when it opens a part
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
BOOL WINAPI wglSwapBuffers(HDC);

static UINT (APIENTRY *new_region)(GLenum);
static void (APIENTRY *read_region)(GLuint, GLint, GLint, GLsizei, GLsizei);
static void (APIENTRY *draw_region)(GLuint, GLint, GLint, GLsizei, GLsizei, GLint, GLint);
static void (APIENTRY *multi_draw_arrays)(GLenum, const GLint *, const GLsizei *, GLsizei);
static void (APIENTRY *multi_draw_elements)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei);
static void (APIENTRY *draw_arrays_instanced)(GLenum, GLint, GLsizei, GLsizei);
static void (APIENTRY *draw_elements_instanced)(GLenum, GLsizei, GLenum, const void *, GLsizei);
static void (APIENTRY *clear_bufferfv)(GLenum, GLint, const GLfloat *);
static void (APIENTRY *clear_bufferfi)(GLenum, GLint, GLfloat, GLint);
static void (APIENTRY *gen_framebuffers)(GLsizei, GLuint *);
static void (APIENTRY *bind_framebuffer)(GLenum, GLuint);
static void (APIENTRY *gen_renderbuffers)(GLsizei, GLuint *);
static void (APIENTRY *bind_renderbuffer)(GLenum, GLuint);
static void (APIENTRY *renderbuffer_storage)(GLenum, GLenum, GLsizei, GLsizei);
static void (APIENTRY *renderbuffer_storage_ms)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static void (APIENTRY *framebuffer_renderbuffer)(GLenum, GLenum, GLenum, GLuint);
static void (APIENTRY *blit_framebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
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

/* The order of a selection: present, copy color and depth of the model from a framebuffer object, draw the highlight
 * with the depth test on and the depth mask off. The model is a blue rectangle at depth 0.25. Of the highlight, the
 * red rectangle behind it must stay hidden and the green one in front must show. */
static void check_copied_depth(const char *what, GLbitfield mask, int front)
{
    GLuint fbo, rb[2];
    GLubyte behind[4] = { 0 }, before[4] = { 0 };
    int ok;
    glDepthMask(GL_TRUE);
    gen_framebuffers(1, &fbo);
    gen_renderbuffers(2, rb);
    bind_framebuffer(0x8D40 /* GL_FRAMEBUFFER */, fbo);
    bind_renderbuffer(0x8D41 /* GL_RENDERBUFFER */, rb[0]);
    renderbuffer_storage(0x8D41, 0x8058 /* GL_RGBA8 */, 400, 300);
    framebuffer_renderbuffer(0x8D40, 0x8CE0 /* GL_COLOR_ATTACHMENT0 */, 0x8D41, rb[0]);
    bind_renderbuffer(0x8D41, rb[1]);
    renderbuffer_storage(0x8D41, 0x88F0 /* GL_DEPTH24_STENCIL8 */, 400, 300);
    framebuffer_renderbuffer(0x8D40, 0x821A /* GL_DEPTH_STENCIL_ATTACHMENT */, 0x8D41, rb[1]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glColor3f(0, 0, 1); rectangle(-0.5f);
    bind_framebuffer(0x8D40, 0);

    while (glGetError()) {}
    glDrawBuffer(front ? GL_FRONT : GL_BACK);
    glReadBuffer(front ? GL_FRONT : GL_BACK);
    glColor3f(1, 1, 1); rectangle(0.9f);
    if (front) glFlush(); else wglSwapBuffers(wglGetCurrentDC());
    bind_framebuffer(0x8CA8 /* GL_READ_FRAMEBUFFER */, fbo);
    blit_framebuffer(0, 0, 400, 300, 0, 0, 400, 300, mask, GL_NEAREST);
    bind_framebuffer(0x8CA8, 0);
    glDepthMask(GL_FALSE);
    glColor3f(1, 0, 0); rectangle(0.5f);
    glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, behind);
    glColor3f(0, 1, 0); rectangle(-0.9f);
    glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, before);
    glDepthMask(GL_TRUE);
    glDrawBuffer(GL_BACK);
    glReadBuffer(GL_BACK);
    glColor3f(1, 1, 1);
    ok = !glGetError() && behind[2] == 255 && !behind[0] && before[1] == 255 && !before[2];
    failures += !ok;
    printf("%s  copied depth, %-34s behind the model %d,%d,%d (expected 0,0,255), in front %d,%d,%d (expected 0,255,0)\n",
           ok ? "ok  " : "FAIL", what, behind[0], behind[1], behind[2], before[0], before[1], before[2]);
}

/* A selection drawn on the picture that is already shown: no copy of the depth, no new drawing of the model. */
static void check_kept_depth(const char *what, int front, int presents, int lists)
{
    GLubyte behind[4] = { 0 }, before[4] = { 0 };
    float depth;
    int i, ok;
    while (glGetError()) {}
    glDepthMask(GL_TRUE);
    glDrawBuffer(GL_BACK);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glColor3f(0, 0, 1); rectangle(-0.5f);
    if (front) glDrawBuffer(GL_FRONT);
    glReadBuffer(front ? GL_FRONT : GL_BACK);
    for (i = 0; i < presents; i++)
    {
        /* something in the front buffer, or the flush shows nothing */
        if (front) { glDepthMask(GL_FALSE); glColor3f(1, 1, 1); rectangle(0.9f); glDepthMask(GL_TRUE); glFlush(); Sleep(10); }
        else wglSwapBuffers(wglGetCurrentDC());
    }
    glDepthMask(GL_FALSE);
    glColor3f(1, 0, 0);
    if (lists) glCallList(lists + 1); else rectangle(0.5f);
    glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, behind);
    glColor3f(0, 1, 0);
    if (lists) glCallList(lists); else rectangle(-0.9f);
    glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, before);
    depth = read_depth();
    glDepthMask(GL_TRUE);
    glDrawBuffer(GL_BACK);
    glReadBuffer(GL_BACK);
    glColor3f(1, 1, 1);
    ok = !glGetError() && !behind[0] && before[1] == 255 && !before[0] && depth > 0.249f && depth < 0.251f;
    failures += !ok;
    printf("%s  kept depth, %-36s behind the model red %d (expected 0), in front green %d (expected 255), depth %.3f "
           "(expected 0.250)\n", ok ? "ok  " : "FAIL", what, behind[0], before[1], depth);
}

/* A clear of a part must leave the kept depth outside of it, a clear of everything must not bring it back. */
static void check_kept_clear(int part)
{
    float inside, outside;
    int ok;
    glClear(GL_DEPTH_BUFFER_BIT);
    rectangle(-0.5f);
    wglSwapBuffers(wglGetCurrentDC());
    if (part) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 60, 60); }
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glReadPixels(20, 20, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &inside);
    glReadPixels(100, 100, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &outside);
    ok = inside > 0.999f && (part ? outside > 0.249f && outside < 0.251f : outside > 0.999f);
    failures += !ok;
    printf("%s  kept depth, clear of %-27s inside %.3f (expected 1.000), outside %.3f (expected %s)\n", ok ? "ok  " : "FAIL",
           part ? "a part" : "everything", inside, outside, part ? "0.250" : "1.000");
}

/* The order of Visual.dll for a preview: draw into a multisampled framebuffer object, copy it to a plain one, read that
 * back. Solid Edge asks for up to 8 samples whatever the GPU can do. */
static void check_preview(int samples)
{
    enum { W = 243, H = 178 };
    static GLubyte got[(W * 3 + 3) / 4 * 4 * H];
    const GLenum formats[2] = { 0x8058 /* GL_RGBA8 */, 0x88F0 /* GL_DEPTH24_STENCIL8 */ };
    const int middle = H / 2 * ((W * 3 + 3) / 4 * 4) + W / 2 * 3;
    GLuint fbo[2], rb[2];
    GLint max = 0;
    GLenum error;
    int i, k, ok;
    while (glGetError()) {}
    glGetIntegerv(0x8D57 /* GL_MAX_SAMPLES */, &max);
    gen_framebuffers(2, fbo);
    for (i = 0; i < 2; i++)
    {
        gen_renderbuffers(2, rb);
        bind_framebuffer(0x8D40, fbo[i]);
        for (k = 0; k < 2; k++)
        {
            bind_renderbuffer(0x8D41, rb[k]);
            if (i) renderbuffer_storage_ms(0x8D41, samples, formats[k], W, H);
            else renderbuffer_storage(0x8D41, formats[k], W, H);
            framebuffer_renderbuffer(0x8D40, k ? 0x821A /* GL_DEPTH_STENCIL_ATTACHMENT */ : 0x8CE0, 0x8D41, rb[k]);
        }
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glColor3f(0, 1, 0); rectangle(0);
    bind_framebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, fbo[0]);
    bind_framebuffer(0x8CA8, fbo[1]);
    blit_framebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    bind_framebuffer(0x8D40, fbo[0]);
    glReadPixels(0, 0, W, H, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, got);
    bind_framebuffer(0x8D40, 0);
    glColor3f(1, 1, 1);
    error = glGetError();
    ok = !error && !got[middle] && got[middle + 1] == 255 && !got[middle + 2];
    failures += !ok;
    printf("%s  preview, %2d samples asked, GPU limit %d %9s blue,green,red %d,%d,%d (expected 0,255,0), error %#x\n",
           ok ? "ok  " : "FAIL", samples, max, "", got[middle], got[middle + 1], got[middle + 2], error);
}

/* A new window must not show memory that nothing was drawn to, and filling it must not change any OpenGL state. */
static void check_new_window(HDC old_dc, HGLRC rc, const PIXELFORMATDESCRIPTOR *pfd)
{
    const COLORREF want = GetSysColor(COLOR_WINDOW);
    HWND wnd = CreateWindowA("STATIC", "new window", WS_POPUP | WS_VISIBLE, 420, 0, 320, 240, NULL, NULL, NULL, NULL);
    HDC dc = GetDC(wnd);
    GLubyte got[4] = { 0 };
    GLfloat clear[4] = { 0 };
    GLenum error;
    int ok;
    while (glGetError()) {}
    glClearColor(0.25f, 0.5f, 0.75f, 0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    wglSetPixelFormat(dc, wglChoosePixelFormat(dc, pfd), pfd);
    ok = wglMakeCurrent(dc, rc);
    glReadPixels(100, 100, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    error = glGetError();
    ok = ok && !error && got[0] == GetRValue(want) && got[1] == GetGValue(want) && got[2] == GetBValue(want) &&
         glIsEnabled(GL_SCISSOR_TEST) && clear[0] == 0.25f && clear[1] == 0.5f && clear[2] == 0.75f;
    failures += !ok;
    printf("%s  new window %d,%d,%d (expected %d,%d,%d), clear color %.2f,%.2f,%.2f, error %#x\n", ok ? "ok  " : "FAIL",
           got[0], got[1], got[2], GetRValue(want), GetGValue(want), GetBValue(want), clear[0], clear[1], clear[2], error);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    wglMakeCurrent(old_dc, rc);
    ReleaseDC(wnd, dc);
    DestroyWindow(wnd);
}

static void check_presents(HDC old_dc, HGLRC rc, const PIXELFORMATDESCRIPTOR *pfd)
{
    HWND wnd = CreateWindowA("STATIC", "presents", WS_POPUP | WS_VISIBLE, 420, 260, 320, 240, NULL, NULL, NULL, NULL);
    HDC dc = GetDC(wnd);
    int size, i, wrong = 0, first = 0;
    GLubyte got[4], bad[4] = { 0 };
    GLenum error;
    while (glGetError()) {}
    wglSetPixelFormat(dc, wglChoosePixelFormat(dc, pfd), pfd);
    wglMakeCurrent(dc, rc);
    for (size = 0; size < 2; size++)
    {
        if (size) SetWindowPos(wnd, NULL, 0, 0, 360, 280, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        glViewport(0, 0, size ? 360 : 320, size ? 280 : 240);
        glClearColor(0.2f, 0.4f, 0.6f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        for (i = 1; i <= 8; i++)
        {
            wglSwapBuffers(dc);
            glReadPixels(100, 100, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
            if (got[0] == 51 && got[1] == 102 && got[2] == 153) continue;
            if (!wrong++) { first = size * 8 + i; memcpy(bad, got, 4); }
        }
    }
    error = glGetError();
    failures += wrong || error;
    printf("%s  picture kept after a present: %d of 16 wrong", wrong || error ? "FAIL" : "ok  ", wrong);
    if (wrong) printf(", first at present %d: %d,%d,%d (expected 51,102,153)", first, bad[0], bad[1], bad[2]);
    printf(", error %#x\n", error);
    glClearColor(0, 0, 0, 0);
    wglMakeCurrent(old_dc, rc);
    glViewport(0, 0, 400, 300);
    ReleaseDC(wnd, dc);
    DestroyWindow(wnd);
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
    LOAD(gen_framebuffers, "glGenFramebuffers");
    LOAD(bind_framebuffer, "glBindFramebuffer");
    LOAD(gen_renderbuffers, "glGenRenderbuffers");
    LOAD(bind_renderbuffer, "glBindRenderbuffer");
    LOAD(renderbuffer_storage, "glRenderbufferStorage");
    LOAD(renderbuffer_storage_ms, "glRenderbufferStorageMultisample");
    LOAD(framebuffer_renderbuffer, "glFramebufferRenderbuffer");
    LOAD(blit_framebuffer, "glBlitFramebuffer");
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

    if (gen_framebuffers && bind_framebuffer && gen_renderbuffers && bind_renderbuffer && renderbuffer_storage &&
        framebuffer_renderbuffer && blit_framebuffer)
    {
        const GLbitfield cd = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT;
        check_copied_depth("after glFlush to the front", cd, 1);
        check_copied_depth("after SwapBuffers", cd, 0);
        check_copied_depth("with stencil, after glFlush", cd | GL_STENCIL_BUFFER_BIT, 1);
        check_copied_depth("with stencil, after SwapBuffers", cd | GL_STENCIL_BUFFER_BIT, 0);
        lists = glGenLists(2);
        glNewList(lists, GL_COMPILE); rectangle(-0.9f); glEndList();
        glNewList(lists + 1, GL_COMPILE); rectangle(0.5f); glEndList();
        check_kept_depth("after SwapBuffers", 0, 1, 0);
        check_kept_depth("after three SwapBuffers", 0, 3, 0);
        check_kept_depth("after glFlush to the front", 1, 1, 0);
        check_kept_depth("after three flushes", 1, 3, 0);
        check_kept_depth("display lists, after SwapBuffers", 0, 1, lists);
        check_kept_depth("display lists, after glFlush", 1, 1, lists);
        check_kept_clear(0);
        check_kept_clear(1);
        if (renderbuffer_storage_ms)
        {
            check_preview(2);
            check_preview(4);
            check_preview(8);
        }
    }

    check_new_window(dc, rc, &pfd);
    check_presents(dc, rc, &pfd);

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
