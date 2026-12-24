/* Checks that the wrapper's own answer for GL_ARRAY_BUFFER_BINDING (MEMDC_GL_QUERY_CACHE) is always the driver's, and times a
 * frame of small draws that ask for it each time, as Visual.dll does. The driver's answer comes from glGetFloatv, which the
 * wrapper always passes on.
 *   query_test.exe [name of the wrapper, default opengl32.dll]
 * Run it with tests/run-query-test.sh. */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>

#define ARRAY_BUFFER 0x8892
#define ELEMENT_BUFFER 0x8893
#define ARRAY_BINDING 0x8894

static int failures;
static HMODULE lib;
static PROC (WINAPI *get_proc)(LPCSTR);
static void (APIENTRY *getiv)(GLenum, GLint *);
static void (APIENTRY *getfv)(GLenum, GLfloat *);
static void (APIENTRY *gen)(GLsizei, GLuint *);
static void (APIENTRY *bind_buffer)(GLenum, GLuint);
static void (APIENTRY *del)(GLsizei, const GLuint *);
static void (APIENTRY *data)(GLenum, ptrdiff_t, const void *, GLenum);

static void *fn(const char *name)
{
    void *p = (void *)get_proc(name);
    if (!p) p = (void *)GetProcAddress(lib, name);
    if (!p) { printf("%s missing\n", name); exit(1); }
    return p;
}

static void same(const char *what, GLint want)
{
    GLint i = -1;
    GLfloat f = -1;
    getiv(ARRAY_BINDING, &i);
    getfv(ARRAY_BINDING, &f);
    if (i != (GLint)f || i != want) { failures++; printf("FAILED %s: wrapper %d, driver %d, expected %d\n", what, i, (GLint)f, want); }
}

static double now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1000 / (double)f.QuadPart;
}

int main(int argc, char **argv)
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    static const GLfloat tri[9] = { -1, -1, 0, -0.9f, -1, 0, -1, -0.9f, 0 };
    static const GLuint index[3] = { 0, 1, 2 };
    HWND w = CreateWindowA("static", "query test", WS_POPUP, 0, 0, 400, 300, NULL, NULL, NULL, NULL);
    HDC dc = GetDC(w);
    HGLRC a, b, (WINAPI *create)(HDC);
    BOOL (WINAPI *current)(HDC, HGLRC), (WINAPI *swap)(HDC), (WINAPI *delete_context)(HGLRC), (WINAPI *share)(HGLRC, HGLRC);
    BOOL (WINAPI *set_format)(HDC, int, const PIXELFORMATDESCRIPTOR *);
    int (WINAPI *choose)(HDC, const PIXELFORMATDESCRIPTOR *);
    void (APIENTRY *push)(GLbitfield), (APIENTRY *pop)(void);
    void (APIENTRY *vertex)(GLint, GLenum, GLsizei, const void *), (APIENTRY *client)(GLenum), (APIENTRY *flush)(void);
    void (APIENTRY *draw)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *);
    GLuint n[4];
    int i, k;

    if (!(lib = LoadLibraryA(argc > 1 ? argv[1] : "opengl32.dll"))) { printf("no wrapper\n"); return 1; }
#define GET(var, name) if (!(var = (void *)GetProcAddress(lib, name))) { printf("%s missing\n", name); return 1; }
    GET(get_proc, "wglGetProcAddress"); GET(create, "wglCreateContext"); GET(current, "wglMakeCurrent");
    GET(swap, "wglSwapBuffers"); GET(delete_context, "wglDeleteContext"); GET(share, "wglShareLists");
    GET(set_format, "wglSetPixelFormat"); GET(choose, "wglChoosePixelFormat");
    GET(getiv, "glGetIntegerv"); GET(getfv, "glGetFloatv"); GET(push, "glPushClientAttrib"); GET(pop, "glPopClientAttrib");
    GET(vertex, "glVertexPointer"); GET(client, "glEnableClientState"); GET(flush, "glFlush");
    if (!set_format(dc, choose(dc, &pfd), &pfd) || !(a = create(dc)) || !(b = create(dc)) || !share(a, b) || !current(dc, a))
    { printf("no OpenGL\n"); return 1; }
    gen = fn("glGenBuffers"); bind_buffer = fn("glBindBuffer"); del = fn("glDeleteBuffers"); data = fn("glBufferData");
    draw = fn("glDrawRangeElements");

    same("at first", 0);
    gen(4, n);
    bind_buffer(ARRAY_BUFFER, n[0]); same("after glBindBuffer", n[0]);
    bind_buffer(ELEMENT_BUFFER, n[1]); same("after binding an index buffer", n[0]);
    push(GL_CLIENT_VERTEX_ARRAY_BIT);
    bind_buffer(ARRAY_BUFFER, n[2]); same("after glPushClientAttrib", n[2]);
    pop(); same("after glPopClientAttrib", n[0]);
    ((void (APIENTRY *)(GLenum, GLuint))fn("glBindBufferARB"))(ARRAY_BUFFER, n[3]); same("after glBindBufferARB", n[3]);
    del(1, &n[2]); same("after deleting another buffer", n[3]);
    current(dc, b); same("in a second context", 0);
    bind_buffer(ARRAY_BUFFER, n[0]); same("bound in the second context", n[0]);
    current(dc, a); same("back in the first", n[3]);
    del(1, &n[3]); same("after deleting the bound buffer", 0);
    current(dc, b); same("in the second again", n[0]);
    current(NULL, NULL);
    current(dc, a);
    bind_buffer(ARRAY_BUFFER, 0); same("unbound", 0);

    bind_buffer(ARRAY_BUFFER, n[0]);
    data(ARRAY_BUFFER, sizeof(tri), tri, 0x88E4);
    bind_buffer(ELEMENT_BUFFER, n[1]);
    data(ELEMENT_BUFFER, sizeof(index), index, 0x88E4);
    vertex(3, GL_FLOAT, 0, NULL);
    client(GL_VERTEX_ARRAY);
    for (k = 0; k < 2; k++)
    {
        double best = 1e9;
        for (i = 0; i < 60; i++)
        {
            double t = now();
            int j;
            for (j = 0; j < 1000; j++)
            {
                GLint bound = 0;
                if (k) getiv(ARRAY_BINDING, &bound);
                bind_buffer(ELEMENT_BUFFER, n[1]);
                draw(GL_TRIANGLES, 0, 2, 3, GL_UNSIGNED_INT, NULL);
            }
            flush();
            t = now() - t;
            if (t < best) best = t;
            if (i % 10 == 0) swap(dc);
        }
        printf("1000 draws %s: %.2f ms\n", k ? "with a query each" : "alone", best);
    }
    {
        double t = now();
        for (i = 0; i < 5000; i++) now();
        printf("5000 x QueryPerformanceCounter and Frequency: %.2f ms\n", now() - t);
    }
    current(NULL, NULL);
    delete_context(a);
    delete_context(b);
    printf("query_test: %d failed\n", failures);
    return failures != 0;
}
