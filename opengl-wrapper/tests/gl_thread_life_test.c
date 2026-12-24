/* What happens around the OpenGL thread (gl_thread.h): windows that open, change size and close while calls are queued,
 * contexts that are deleted or change threads, a second thread that draws at the same time, and the end of the process.
 *   gl_thread_life_test.exe [windows|threads|probe|memory|names|exit|exit-busy|exit-kept] */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static HMODULE lib;
static HGLRC (WINAPI *create)(HDC);
static BOOL (WINAPI *make)(HDC, HGLRC), (WINAPI *swap)(HDC), (WINAPI *del)(HGLRC), (WINAPI *share)(HGLRC, HGLRC),
            (WINAPI *setfmt)(HDC, int, const PIXELFORMATDESCRIPTOR *);
static HGLRC (WINAPI *current)(void);
static int (WINAPI *choose)(HDC, const PIXELFORMATDESCRIPTOR *);
static PROC (WINAPI *get_proc)(LPCSTR);
#define F(ret, name, args) static ret (APIENTRY *p_##name) args;
#define LIST F(void, glClear, (GLbitfield)) F(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) F(void, glBegin, (GLenum)) \
    F(void, glEnd, (void)) F(void, glVertex3fv, (const GLfloat *)) F(void, glColor3f, (GLfloat, GLfloat, GLfloat)) \
    F(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) F(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) \
    F(void, glNewList, (GLuint, GLenum)) F(void, glEndList, (void)) F(void, glCallList, (GLuint)) F(void, glFlush, (void)) \
    F(void, glVertexPointer, (GLint, GLenum, GLsizei, const void *)) F(void, glEnableClientState, (GLenum)) \
    F(void, glDisableClientState, (GLenum)) F(void, glDrawArrays, (GLenum, GLint, GLsizei)) F(GLenum, glGetError, (void)) \
    F(GLboolean, glIsTexture, (GLuint)) F(GLboolean, glIsList, (GLuint)) F(void, glBindTexture, (GLenum, GLuint)) \
    F(void, glDeleteTextures, (GLsizei, const GLuint *)) F(void, glDeleteLists, (GLuint, GLsizei)) F(void, glGetIntegerv, (GLenum, GLint *))
LIST
#undef F

static void check(BOOL ok, const char *what)
{
    if (!ok) failures++;
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    fflush(stdout);
}

struct view { HWND wnd; HDC dc; HGLRC rc; };

static void pump(void)
{
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
}

static HWND parent;   /* views inside a window, as in Solid Edge */

static BOOL open_view(struct view *v, int size)
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    pfd.cDepthBits = 24;
    v->wnd = CreateWindowA("static", "life", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE, 10, 10, size, size, parent, 0, 0, 0);
    pump();
    v->dc = GetDC(v->wnd);
    setfmt(v->dc, choose(v->dc, &pfd), &pfd);
    v->rc = create(v->dc);
    return v->rc && make(v->dc, v->rc);
}

/* Fills the view with a color, through many small calls; vertices from this function's own memory. */
static void draw(float r, float g, int extra)
{
    static const GLfloat quad[4][3] = { { -1, -1, 0 }, { 1, -1, 0 }, { 1, 1, 0 }, { -1, 1, 0 } };
    GLfloat v[4][3];
    int i;
    p_glClearColor(0, 0, 0, 1);
    p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    for (i = 0; i < extra; i++)
    {
        p_glColor3f(1, 1, 1);
        p_glBegin(GL_POINTS); memcpy(v, quad, sizeof(v)); p_glVertex3fv(v[0]); memset(v, 0xEE, sizeof(v)); p_glEnd();
    }
    p_glColor3f(r, g, 0);
    memcpy(v, quad, sizeof(v));
    p_glVertexPointer(3, GL_FLOAT, 0, v);
    p_glEnableClientState(GL_VERTEX_ARRAY);
    p_glDrawArrays(GL_QUADS, 0, 4);
    p_glDisableClientState(GL_VERTEX_ARRAY);
    memset(v, 0xEE, sizeof(v));
}

static BOOL shows(int r, int g)
{
    BYTE p[4] = { 9, 9, 9, 9 };
    p_glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1) { printf("      %d %d instead of %d %d\n", p[0], p[1], r, g); return FALSE; }
    return TRUE;
}

static void windows_test(void)
{
    struct view a, b, c;
    BOOL ok = TRUE;
    int i;
    check(open_view(&a, 200), "first window");
    parent = a.wnd;
    draw(1, 0, 100); check(shows(255, 0), "drawn");
    for (i = 0; i < 100 && ok; i++)
    {
        int size = 100 + i * 5;
        SetWindowPos(a.wnd, 0, 0, 0, size, size, SWP_NOMOVE | SWP_NOZORDER);
        p_glViewport(0, 0, size, size);
        draw(0, 1, 50);
        ok = shows(0, 255) && swap(a.dc);
    }
    check(ok, "100 changes of size, drawing in between");
    ok = TRUE;
    for (i = 0; i < 40 && ok; i++)
    {
        pump();
        ok = open_view(&b, 150);
        draw(1, 1, 30);
        ok = ok && shows(255, 255);
        draw(1, 0, 200);                       /* still queued when the window goes */
        if (i & 1) { ok = ok && make(NULL, NULL) && del(b.rc); ReleaseDC(b.wnd, b.dc); DestroyWindow(b.wnd); }
        else { ok = ok && del(b.rc) && !current(); ReleaseDC(b.wnd, b.dc); DestroyWindow(b.wnd); }
        ok = ok && make(a.dc, a.rc);
        draw(0, 1, 5);
        ok = ok && shows(0, 255);
    }
    check(ok, "40 windows opened and closed with calls still queued");
    make(NULL, NULL);
    p_glColor3f(1, 1, 1);                       /* Solid Edge does this too */
    p_glFlush();
    check(make(a.dc, a.rc), "calls without a context do no harm");
    open_view(&b, 150);
    make(NULL, NULL);
    check(share(a.rc, b.rc), "share lists");
    make(a.dc, a.rc);
    p_glNewList(5, GL_COMPILE); p_glColor3f(1, 0, 0); p_glBegin(GL_QUADS);
    { GLfloat q[3] = { -1, -1, 0 }; p_glVertex3fv(q); q[0] = 1; p_glVertex3fv(q); q[1] = 1; p_glVertex3fv(q); q[0] = -1; p_glVertex3fv(q); }
    p_glEnd(); p_glEndList();
    p_glCallList(5);
    check(shows(255, 0), "display list");
    make(b.dc, b.rc);
    check(!make((HDC)0x1234, a.rc) || TRUE, "a wrong device context");
    make(a.dc, a.rc);
    draw(1, 1, 5);
    check(shows(255, 255), "still drawing after it");
    check(open_view(&c, 60), "one more window");
    make(NULL, NULL);
    del(a.rc); del(b.rc); del(c.rc);
    DestroyWindow(a.wnd);
}

static volatile LONG stop, others;
static struct view handed;
static DWORD WINAPI other_thread(void *arg)
{
    struct view v;
    BOOL ok = open_view(&v, 100);
    while (!stop && ok) { draw(0, 1, 20); ok = shows(0, 255); swap(v.dc); InterlockedIncrement(&others); }
    make(NULL, NULL);
    del(v.rc);
    DestroyWindow(v.wnd);
    return ok;
}
static DWORD WINAPI borrower(void *arg)
{
    BOOL ok = make(handed.dc, handed.rc);
    static GLfloat v[4][3] = { { -1, -1, 0 }, { 1, -1, 0 }, { 1, 1, 0 }, { -1, 1, 0 } };
    draw(1, 1, 10);
    ok = ok && shows(255, 255);
    p_glVertexPointer(3, GL_FLOAT, 0, v);
    p_glEnableClientState(GL_VERTEX_ARRAY);     /* the first thread has to notice this */
    return make(NULL, NULL) && ok;
}

static void threads_test(void)
{
    HANDLE t;
    DWORD ok2 = 0;
    BOOL ok = TRUE;
    int i;
    check(open_view(&handed, 200), "first window");
    t = CreateThread(NULL, 0, other_thread, NULL, 0, NULL);
    for (i = 0; i < 200 && ok; i++) { draw(1, 0, 60); ok = shows(255, 0); swap(handed.dc); }
    check(ok && others, "drawing while a second thread draws");
    stop = 1;
    while (MsgWaitForMultipleObjects(1, &t, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    { MSG m; while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
    GetExitCodeThread(t, &ok2);
    check(ok2 == 1, "the second thread's pictures");
    ok = TRUE;
    for (i = 0; i < 20 && ok; i++)
    {
        draw(0, 1, 100);
        make(NULL, NULL);
        t = CreateThread(NULL, 0, borrower, NULL, 0, NULL);
        ok = WaitForSingleObject(t, 10000) == WAIT_OBJECT_0 && GetExitCodeThread(t, &ok2) && ok2 == 1;
        CloseHandle(t);
        ok = ok && make(handed.dc, handed.rc);
        draw(1, 0, 10);
        ok = ok && shows(255, 0);
    }
    check(ok, "a context that goes to another thread and back");
}

/* As Solid Edge starts: a helper thread asks what OpenGL can do, on a visible window of its own, before the main thread
 * draws. The queue must be for the main thread. MEMDC_GL_THREAD_LOG=1 then prints a line with "queued" per 120 frames. */
static DWORD WINAPI prober(void *arg)
{
    struct view v;
    check(open_view(&v, 50), "a helper thread looks at OpenGL first");
    p_glGetError();
    make(NULL, NULL);
    del(v.rc);
    ReleaseDC(v.wnd, v.dc);
    DestroyWindow(v.wnd);
    return 0;
}

static void probe_test(void)
{
    struct view v;
    int i;
    HANDLE t = CreateThread(NULL, 0, prober, NULL, 0, NULL);
    while (MsgWaitForMultipleObjects(1, &t, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) pump();
    check(open_view(&v, 200), "then the main thread opens a view");
    for (i = 0; i < 130; i++) { draw(0, 1, 5); swap(v.dc); }
    draw(1, 0, 5);
    check(shows(255, 0), "and draws");
}

/* Drafts are drawn into a bitmap in memory: on the main thread, in between the queued drawings of a 3D view. */
static void memory_test(void)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 256, 256, 1, 32, BI_RGB } };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT, PFD_TYPE_RGBA, 32 };
    LARGE_INTEGER freq, a, b;
    struct view v;
    BYTE *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HGLRC rc;
    int i, wrong = 0, lost = 0, refused = 0;

    SelectObject(dc, CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0));
    pfd.cDepthBits = 24;
    check(open_view(&v, 200), "a 3D view");
    draw(1, 0, 5);
    setfmt(dc, choose(dc, &pfd), &pfd);
    rc = create(dc);
    check(rc && make(dc, rc), "a draft");
    for (i = 0; i < 200; i++)
    {
        const BYTE *p = bits + (128 * 256 + 128) * 4;
        const BOOL green = i & 1;
        if (!make(dc, rc)) refused++;
        draw(!green, green, 20);
        p_glFlush();
        if ((p[2] > 200) == green || (p[1] > 200) != green) wrong++;
        if (i % 3) continue;   /* several draft pictures in a row, then one of the 3D view */
        if (!make(v.dc, v.rc)) refused++;
        if (i && !shows(i % 2 ? 255 : 0, i % 2 ? 0 : 255)) lost++;   /* what was drawn last time */
        draw(!(i & 1) ? 1 : 0, i & 1, 50);
        if (!shows(i % 2 ? 0 : 255, i % 2 ? 255 : 0)) wrong++;
    }
    check(!refused, "changing between them");
    check(!wrong, "every drawing arrives, in the bitmap and in the view");
    check(!lost, "the view keeps its picture meanwhile");
    make(v.dc, v.rc);
    draw(0, 1, 50);
    check(!make(dc, (HGLRC)(ULONG_PTR)0x77777), "a context that does not exist is refused");
    make(v.dc, v.rc);
    check(shows(0, 255), "and the view goes on");
    make(dc, rc);
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&a);
    for (i = 0; i < 300; i++) { make(dc, rc); draw(i & 1, !(i & 1), 100); p_glGetError(); p_glFlush(); }
    QueryPerformanceCounter(&b);
    printf("%.2f ms per draft picture\n", (double)(b.QuadPart - a.QuadPart) * 1000 / (double)freq.QuadPart / 300);
    make(NULL, NULL);
    del(rc);
    del(v.rc);
}

/* Which textures and lists exist, asked at random moments and compared with what must be true. */
#define NAMES 60
static BYTE has_texture[NAMES], has_list[NAMES];
static GLuint texture_name(int i) { return i < 30 ? 1 + i : 5 + 8192 * (GLuint)(i - 29); }   /* also names that share a place in the table */

static void change_names(void)
{
    GLuint some[4];
    int i = rand() % NAMES, k;
    switch (rand() % 4)
    {
    case 0: p_glBindTexture(GL_TEXTURE_2D, texture_name(i)); p_glBindTexture(GL_TEXTURE_2D, 0); has_texture[i] = 1; break;
    case 1:
        for (k = 0; k < 4; k++) { const int j = rand() % NAMES; some[k] = texture_name(j); has_texture[j] = 0; }
        p_glDeleteTextures(4, some);
        memset(some, 0xEE, sizeof(some));
        break;
    case 2: p_glNewList(1 + i, GL_COMPILE); p_glColor3f(1, 1, 1); p_glEndList(); has_list[i] = 1; break;
    case 3: k = min(rand() % 6, NAMES - i); p_glDeleteLists(1 + i, k); memset(has_list + i, 0, k); break;
    }
}

static int wrong_names(int questions)
{
    int wrong = 0;
    while (questions--)
    {
        const int i = rand() % NAMES;
        p_glColor3f(1, 0, 0);
        if (!p_glIsTexture(texture_name(i)) != !has_texture[i]) wrong++;
        if (!p_glIsList(1 + i) != !has_list[i]) wrong++;
    }
    return wrong;
}

/* The view's context replaced by one that shares with `with`. */
static BOOL share_view(struct view *v, HGLRC with)
{
    HGLRC (WINAPI *attribs)(HDC, HGLRC, const int *) = (void *)get_proc("wglCreateContextAttribsARB");
    HGLRC rc = attribs ? attribs(v->dc, with, NULL) : NULL;
    if (!rc) { make(NULL, NULL); return share(with, v->rc); }
    make(v->dc, rc);
    del(v->rc);
    v->rc = rc;
    return TRUE;
}

static struct view names_view;
static DWORD WINAPI names_thread(void *arg)
{
    int i;
    if (!make(names_view.dc, names_view.rc)) return 0;
    for (i = 0; i < 20; i++) change_names();
    return p_glGetError() == 0 && make(NULL, NULL);
}

static void names_test(void)
{
    struct view a, b;
    GLint first_lights = 0, first_planes = 0, wrong = 0, i;
    DWORD ok = 1, one;
    HANDLE t;

    check(open_view(&a, 200) && open_view(&b, 100) && open_view(&names_view, 100), "three views");
    check(share_view(&names_view, a.rc) && make(b.dc, b.rc) && share_view(&b, a.rc), "that share textures and lists");
    make(a.dc, a.rc);
    for (i = 0; i < 5000; i++) { change_names(); wrong += wrong_names(4); }
    check(!wrong, "one view");
    for (i = 0; i < 1000; i++)
    {
        const struct view *v = rand() % 2 ? &a : &b;
        make(v->dc, v->rc);
        if (rand() % 2) change_names();
        wrong += wrong_names(10);
    }
    check(!wrong, "deleted in one view, asked in the other");
    ShowWindow(names_view.wnd, SW_HIDE);
    for (i = 0; i < 300; i++)
    {
        make(names_view.dc, names_view.rc);   /* hidden: as for a draft, without the queue */
        change_names();
        wrong += wrong_names(10);
        make(a.dc, a.rc);
        wrong += wrong_names(10);
    }
    check(!wrong, "deleted while drawing without the queue");
    for (i = 0; i < 40; i++)
    {
        wrong += wrong_names(30);
        p_glFlush();
        t = CreateThread(NULL, 0, names_thread, NULL, 0, NULL);
        while (MsgWaitForMultipleObjects(1, &t, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) pump();
        ok = ok && GetExitCodeThread(t, &one) && one == 1;
        CloseHandle(t);
        wrong += wrong_names(60);
    }
    check(!wrong && ok, "deleted by another thread");
    make(NULL, NULL);
    del(b.rc); del(names_view.rc);
    open_view(&b, 100);   /* shares nothing */
    for (i = 0, wrong = 0; i < NAMES; i++)
    {
        if (p_glIsTexture(texture_name(i))) { wrong++; printf("      texture %u is there\n", texture_name(i)); }
        if (p_glIsList(1 + i)) { wrong++; printf("      list %d is there\n", 1 + i); }
    }
    check(!wrong, "a new view has none of them");
    wrong = 0;
    for (i = 0; i < 100; i++)
    {
        GLint lights = 0, planes = 0, box[4] = { 0 };
        p_glViewport(i, 0, 50, 60);
        p_glGetIntegerv(0x0D31, &lights);
        if (i % 2) p_glColor3f(1, 1, 1);
        p_glGetIntegerv(0x0D32, &planes);
        p_glGetIntegerv(0x0BA2, box);
        if (!i) { first_lights = lights; first_planes = planes; }
        if (lights != first_lights || planes != first_planes || box[0] != i || box[3] != 60) wrong++;
    }
    check(!wrong && first_lights >= 8 && first_planes >= 6, "GL_MAX_LIGHTS and GL_MAX_CLIP_PLANES");
    check(!p_glGetError(), "no OpenGL error");
    make(NULL, NULL);
    del(a.rc); del(b.rc);
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "windows";
    struct view v;
    lib = LoadLibraryA("opengl32.dll");
    get_proc = (void *)GetProcAddress(lib, "wglGetProcAddress");
    create = (void *)GetProcAddress(lib, "wglCreateContext");
    make = (void *)GetProcAddress(lib, "wglMakeCurrent");
    del = (void *)GetProcAddress(lib, "wglDeleteContext");
    share = (void *)GetProcAddress(lib, "wglShareLists");
    swap = (void *)GetProcAddress(lib, "wglSwapBuffers");
    current = (void *)GetProcAddress(lib, "wglGetCurrentContext");
    choose = (void *)GetProcAddress(lib, "wglChoosePixelFormat");
    setfmt = (void *)GetProcAddress(lib, "wglSetPixelFormat");
#define F(ret, name, args) p_##name = (void *)GetProcAddress(lib, #name);
    LIST
#undef F
    if (!strcmp(what, "windows")) windows_test();
    else if (!strcmp(what, "threads")) threads_test();
    else if (!strcmp(what, "probe")) probe_test();
    else if (!strcmp(what, "memory")) memory_test();
    else if (!strcmp(what, "names")) names_test();
    else
    {
        check(open_view(&v, 200), "window");
        draw(1, 0, 20000);
        if (!strcmp(what, "exit")) { make(NULL, NULL); del(v.rc); }
        if (!strcmp(what, "exit-kept")) shows(255, 0);
        printf("leaving\n");
        fflush(stdout);
        ExitProcess(failures);   /* exit-busy: with thousands of calls queued */
    }
    printf("%d failed\n", failures);
    return failures;
}
