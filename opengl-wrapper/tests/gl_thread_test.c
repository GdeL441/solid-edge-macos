/* Checks that drawing through the OpenGL thread (gl_thread.h, MEMDC_GL_THREAD) gives the same pictures as without it, and
 * times frames of many small draw calls.
 *   gl_thread_test.exe [wrapper, default opengl32.dll] [frames] [draws per frame for the speed part, 0 = none] [first picture]
 * Prints a checksum per frame. Random drawing, the same for the same frame number: from buffer objects, from the program's
 * memory (overwritten right after each call), single vertices, display lists, matrices, lights, two contexts, buffers
 * deleted while they are in use. tests/run-gl-thread-test.sh runs it with the thread and without and compares. */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIZE 256
#define VBOS 8

static HMODULE lib;
static PROC (WINAPI *get_proc)(LPCSTR);
#define G(ret, name, args) static ret (APIENTRY *p_##name) args;
#define GL_LIST \
    G(void, glClear, (GLbitfield)) G(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    G(void, glEnable, (GLenum)) G(void, glDisable, (GLenum)) G(void, glBegin, (GLenum)) G(void, glEnd, (void)) \
    G(void, glVertex3fv, (const GLfloat *)) G(void, glNormal3fv, (const GLfloat *)) G(void, glColor4ubv, (const GLubyte *)) \
    G(void, glColor3f, (GLfloat, GLfloat, GLfloat)) G(void, glMaterialfv, (GLenum, GLenum, const GLfloat *)) \
    G(void, glLightfv, (GLenum, GLenum, const GLfloat *)) G(void, glMatrixMode, (GLenum)) G(void, glLoadIdentity, (void)) \
    G(void, glLoadMatrixf, (const GLfloat *)) G(void, glMultMatrixd, (const GLdouble *)) G(void, glPushMatrix, (void)) \
    G(void, glPopMatrix, (void)) G(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) \
    G(void, glVertexPointer, (GLint, GLenum, GLsizei, const void *)) G(void, glNormalPointer, (GLenum, GLsizei, const void *)) \
    G(void, glColorPointer, (GLint, GLenum, GLsizei, const void *)) \
    G(void, glEnableClientState, (GLenum)) G(void, glDisableClientState, (GLenum)) G(void, glPushClientAttrib, (GLbitfield)) \
    G(void, glPopClientAttrib, (void)) G(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
    G(void, glDrawElements, (GLenum, GLsizei, GLenum, const void *)) G(void, glNewList, (GLuint, GLenum)) \
    G(void, glEndList, (void)) G(void, glCallLists, (GLsizei, GLenum, const void *)) G(void, glPushAttrib, (GLbitfield)) \
    G(void, glPopAttrib, (void)) G(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    G(void, glPixelStorei, (GLenum, GLint)) G(GLenum, glGetError, (void)) G(void, glGetIntegerv, (GLenum, GLint *)) \
    G(void, glDepthFunc, (GLenum)) G(void, glClipPlane, (GLenum, const GLdouble *)) G(void, glFlush, (void)) \
    G(void, glFinish, (void)) G(void, glReadBuffer, (GLenum)) \
    G(GLboolean, glIsTexture, (GLuint)) G(void, glBindTexture, (GLenum, GLuint))
#define EXT_LIST \
    G(void, glBindBuffer, (GLenum, GLuint)) G(void, glGenBuffers, (GLsizei, GLuint *)) \
    G(void, glDeleteBuffers, (GLsizei, const GLuint *)) G(void, glBufferData, (GLenum, ptrdiff_t, const void *, GLenum)) \
    G(void, glDrawRangeElements, (GLenum, GLuint, GLuint, GLsizei, GLenum, const void *)) \
    G(GLuint, glCreateShader, (GLenum)) G(void, glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) \
    G(void, glCompileShader, (GLuint)) G(GLuint, glCreateProgram, (void)) G(void, glAttachShader, (GLuint, GLuint)) \
    G(void, glLinkProgram, (GLuint)) G(void, glUseProgram, (GLuint)) G(GLint, glGetUniformLocation, (GLuint, const char *)) \
    G(void, glUniform4fv, (GLint, GLsizei, const GLfloat *)) G(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    G(void, glUniform1f, (GLint, GLfloat)) G(void, glClientActiveTexture, (GLenum)) G(void, glGenVertexArrays, (GLsizei, GLuint *)) \
    G(void, glBindVertexArray, (GLuint)) G(void, glEnableVertexAttribArray, (GLuint)) G(void, glDisableVertexAttribArray, (GLuint)) \
    G(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))
GL_LIST
EXT_LIST
#undef G

static unsigned seed;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }
static float frnd(void) { return rnd(2001) / 1000.0f - 1.0f; }
static void spoil(void *p, size_t n) { memset(p, 0xEE, n); }

struct vertex { float pos[3], normal[3]; BYTE color[4]; };
#define VERTS 60
static void fill(struct vertex *v)
{
    int i, k;
    float cx = frnd() * 0.8f, cy = frnd() * 0.8f, cz = frnd() * 0.8f;
    for (i = 0; i < VERTS; i++)
    {
        v[i].pos[0] = cx + frnd() * 0.3f; v[i].pos[1] = cy + frnd() * 0.3f; v[i].pos[2] = cz + frnd() * 0.2f;
        for (k = 0; k < 3; k++) v[i].normal[k] = frnd();
        for (k = 0; k < 4; k++) v[i].color[k] = (BYTE)rnd(256);
    }
}

struct context { HGLRC rc; HDC dc; HWND wnd; GLuint vbo[VBOS], ibo[VBOS], list, prog, vao; GLint u_color, u_matrix; };

static void fill_buffers(struct context *c, int k)
{
    struct vertex v[VERTS];
    USHORT ix[VERTS];
    int i;
    fill(v);
    for (i = 0; i < VERTS; i++) ix[i] = (USHORT)rnd(VERTS);
    p_glBindBuffer(0x8892, c->vbo[k]);
    p_glBufferData(0x8892, sizeof(v), v, 0x88E4);
    p_glBindBuffer(0x8893, c->ibo[k]);
    p_glBufferData(0x8893, sizeof(ix), ix, 0x88E4);
    p_glBindBuffer(0x8892, 0);
    p_glBindBuffer(0x8893, 0);
    spoil(v, sizeof(v));
    spoil(ix, sizeof(ix));
}

static void pointers(const BYTE *base)
{
    p_glVertexPointer(3, GL_FLOAT, sizeof(struct vertex), base);
    p_glNormalPointer(GL_FLOAT, sizeof(struct vertex), base + 12);
    p_glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(struct vertex), base + 24);
}

static void arrays(BOOL on)
{
    void (APIENTRY *f)(GLenum) = on ? p_glEnableClientState : p_glDisableClientState;
    f(GL_VERTEX_ARRAY); f(GL_NORMAL_ARRAY); f(GL_COLOR_ARRAY);
}

static GLuint shader(GLenum type, const char *text)
{
    GLuint s = p_glCreateShader(type);
    p_glShaderSource(s, 1, &text, NULL);
    p_glCompileShader(s);
    return s;
}

static void setup(struct context *c)
{
    int i, k;
    float v[3];
    p_glGenBuffers(VBOS, c->vbo);
    p_glGenBuffers(VBOS, c->ibo);
    for (i = 0; i < VBOS; i++) fill_buffers(c, i);
    c->list = 100;
    for (i = 0; i < 4; i++)
    {
        p_glNewList(c->list + i, GL_COMPILE);
        p_glBegin(GL_TRIANGLES);
        for (k = 0; k < 9; k++) { v[0] = frnd(); v[1] = frnd(); v[2] = frnd(); p_glVertex3fv(v); spoil(v, sizeof(v)); }
        p_glEnd();
        p_glEndList();
    }
    c->prog = p_glCreateProgram();
    p_glAttachShader(c->prog, shader(0x8B31, "uniform mat4 m; void main(){ gl_Position = m * gl_Vertex; }"));
    p_glAttachShader(c->prog, shader(0x8B30, "uniform vec4 c[2]; void main(){ gl_FragColor = c[0] + c[1]; }"));
    p_glLinkProgram(c->prog);
    c->u_color = p_glGetUniformLocation(c->prog, "c[0]");
    c->u_matrix = p_glGetUniformLocation(c->prog, "m");
    p_glGenVertexArrays(1, &c->vao);
    p_glViewport(0, 0, SIZE, SIZE);
    p_glEnable(GL_DEPTH_TEST);
    p_glEnable(GL_LIGHT0);
}

static void buffer_draw(struct context *c, BOOL range)
{
    const int k = rnd(VBOS), n = 3 * (1 + rnd(VERTS / 3)), first = 0;
    p_glBindBuffer(0x8892, c->vbo[k]);
    pointers(NULL);
    p_glBindBuffer(0x8893, c->ibo[k]);
    arrays(TRUE);
    if (range) p_glDrawRangeElements(GL_TRIANGLES, 0, VERTS - 1, n, GL_UNSIGNED_SHORT, NULL);
    else if (rnd(2)) p_glDrawArrays(GL_TRIANGLES, first, n);
    else p_glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, NULL);
    if (rnd(4)) arrays(FALSE);
    if (rnd(4)) p_glBindBuffer(0x8892, 0);
    if (rnd(4)) p_glBindBuffer(0x8893, 0);
}

static void step(struct context *c)
{
    struct vertex v[VERTS];
    USHORT ix[VERTS];
    float f[32];
    double d[16];
    int i, k;

    switch (rnd(16))
    {
    case 0: case 1: case 2: case 3: buffer_draw(c, TRUE); break;
    case 4: buffer_draw(c, FALSE); break;
    case 5:   /* everything from the program's memory */
        fill(v);
        for (i = 0; i < VERTS; i++) ix[i] = (USHORT)rnd(VERTS);
        p_glBindBuffer(0x8892, 0);
        p_glBindBuffer(0x8893, 0);
        pointers((BYTE *)v);
        arrays(TRUE);
        p_glDrawRangeElements(GL_TRIANGLES, 0, VERTS - 1, 30, GL_UNSIGNED_SHORT, ix);
        arrays(FALSE);
        spoil(v, sizeof(v)); spoil(ix, sizeof(ix));
        break;
    case 6:   /* vertices from a buffer, indices from memory; and the other way round */
        k = rnd(VBOS);
        for (i = 0; i < VERTS; i++) ix[i] = (USHORT)rnd(VERTS);
        p_glBindBuffer(0x8893, 0);
        p_glBindBuffer(0x8892, c->vbo[k]);
        pointers(NULL);
        arrays(TRUE);
        p_glDrawElements(GL_TRIANGLES, 30, GL_UNSIGNED_SHORT, ix);
        spoil(ix, sizeof(ix));
        fill(v);
        p_glBindBuffer(0x8893, c->ibo[k]);
        p_glBindBuffer(0x8892, 0);
        p_glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(struct vertex), v[0].color);
        p_glDrawRangeElements(GL_TRIANGLES, 0, VERTS - 1, 30, GL_UNSIGNED_SHORT, NULL);
        arrays(FALSE);
        spoil(v, sizeof(v));
        break;
    case 7:   /* pointers set by someone else, put back. Mesa goes on reading the program's memory after glPopClientAttrib
               * (gl_pop_client_mesa.c), so that memory stays as it is here: else the picture depends on chance */
    {
        static struct vertex keep[VERTS];
        static BOOL filled;
        if (!filled) { fill(keep); filled = TRUE; }
        p_glPushClientAttrib(0xffffffff);
        p_glBindBuffer(0x8892, 0);
        pointers((BYTE *)keep);
        arrays(TRUE);
        p_glDrawArrays(GL_TRIANGLES, 0, 12);
        p_glPopClientAttrib();
        break;
    }
    case 8:
        p_glBegin(GL_TRIANGLES);
        for (i = 0; i < 12; i++)
        {
            BYTE col[4] = { (BYTE)rnd(256), (BYTE)rnd(256), (BYTE)rnd(256), 255 };
            for (k = 0; k < 6; k++) f[k] = frnd();
            p_glColor4ubv(col); p_glNormal3fv(f + 3); p_glVertex3fv(f);
            spoil(col, 4); spoil(f, sizeof(f));
        }
        p_glEnd();
        break;
    case 9:
        for (i = 0; i < 4; i++) f[i] = (frnd() + 1) / 2;
        p_glMaterialfv(GL_FRONT_AND_BACK, rnd(2) ? GL_AMBIENT_AND_DIFFUSE : GL_SPECULAR, f);
        spoil(f, sizeof(f));
        f[0] = rnd(100);
        p_glMaterialfv(GL_FRONT_AND_BACK, GL_SHININESS, f);
        for (i = 0; i < 4; i++) f[i] = frnd();
        p_glLightfv(GL_LIGHT0, rnd(2) ? GL_POSITION : GL_DIFFUSE, f);
        spoil(f, sizeof(f));
        break;
    case 10:
        for (i = 0; i < 16; i++) d[i] = i % 5 ? frnd() * 0.05 : 1;
        p_glMatrixMode(GL_MODELVIEW);
        if (rnd(4)) p_glMultMatrixd(d); else p_glLoadIdentity();
        spoil(d, sizeof(d));
        break;
    case 11:
    {
        BYTE lists[3] = { (BYTE)(c->list + rnd(4)), (BYTE)(c->list + rnd(4)), (BYTE)(c->list + rnd(4)) };
        p_glColor3f(frnd(), frnd(), frnd());
        p_glCallLists(3, GL_UNSIGNED_BYTE, lists);
        spoil(lists, 3);
        break;
    }
    case 12:  /* a buffer that queued draws still use */
        k = rnd(VBOS);
        buffer_draw(c, TRUE);
        p_glDeleteBuffers(1, &c->vbo[k]);
        p_glDeleteBuffers(1, &c->ibo[k]);
        c->vbo[k] = c->ibo[k] = 0xEEEEEE;
        p_glGenBuffers(1, &c->vbo[k]);
        p_glGenBuffers(1, &c->ibo[k]);
        fill_buffers(c, k);
        arrays(FALSE);
        break;
    case 13:
        p_glUseProgram(c->prog);
        for (i = 0; i < 8; i++) f[i] = (frnd() + 1) / 4;
        p_glUniform4fv(c->u_color, 2, f);
        spoil(f, sizeof(f));
        for (i = 0; i < 16; i++) f[i] = i % 5 ? frnd() * 0.1f : 1;
        p_glUniformMatrix4fv(c->u_matrix, 1, GL_FALSE, f);
        spoil(f, sizeof(f));
        buffer_draw(c, TRUE);
        p_glUseProgram(0);
        break;
    case 14:
        i = rnd(4);
        if (i == 0) { if (rnd(2)) p_glEnable(GL_LIGHTING); else p_glDisable(GL_LIGHTING); }
        if (i == 1) { GLint x = 0; p_glGetIntegerv(GL_MATRIX_MODE, &x); p_glMatrixMode(x); }
        if (i == 2) p_glFlush();
        if (i == 3)
        {
            for (k = 0; k < 4; k++) d[k] = frnd();
            p_glClipPlane(GL_CLIP_PLANE0, d);
            spoil(d, sizeof(d));
            if (rnd(2)) p_glEnable(GL_CLIP_PLANE0); else p_glDisable(GL_CLIP_PLANE0);
        }
        break;
    case 15:  /* a vertex array object, its generic array in memory */
        fill(v);
        p_glBindBuffer(0x8892, 0);
        p_glBindVertexArray(c->vao);
        p_glVertexPointer(3, GL_FLOAT, sizeof(struct vertex), v);
        p_glEnableClientState(GL_VERTEX_ARRAY);
        p_glColor3f(frnd(), frnd(), frnd());
        p_glDrawArrays(GL_TRIANGLES, 0, 9);
        p_glDisableClientState(GL_VERTEX_ARRAY);
        p_glBindVertexArray(0);
        spoil(v, sizeof(v));
        break;
    }
}

static unsigned checksum(const BYTE *p, size_t n)
{
    unsigned h = 2166136261u;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

/* As many small draws as a large part has, and some work of the program's own before each. */
static void speed(struct context *c, BOOL (WINAPI *swap)(HDC), int draws)
{
    LARGE_INTEGER f, a, b;
    const int own = getenv("OWN_NS") ? atoi(getenv("OWN_NS")) : 3000;
    float m[4] = { 0.5f, 0.5f, 0.5f, 1 };
    int frame, i, k;
    GLint lights;

    for (i = 1; i <= 3; i++) p_glBindTexture(GL_TEXTURE_2D, i);
    p_glBindTexture(GL_TEXTURE_2D, 0);
    QueryPerformanceFrequency(&f);
    for (frame = 0; frame < 250; frame++)
    {
        if (frame == 10) QueryPerformanceCounter(&a);
        p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (i = 0; i < draws; i++)
        {
            volatile int spin = own / 2;
            while (spin) spin--;
            k = i % VBOS;
            if (i % 27 == 0) p_glIsTexture(1 + i % 3);   /* as Solid Edge does */
            if (i % 89 == 0) p_glGetIntegerv(0x0D31, &lights);
            p_glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, m);
            p_glBindBuffer(0x8892, c->vbo[k]);
            pointers(NULL);
            p_glBindBuffer(0x8893, c->ibo[k]);
            arrays(TRUE);
            p_glDrawRangeElements(GL_TRIANGLES, 0, VERTS - 1, 3, GL_UNSIGNED_SHORT, NULL);
            arrays(FALSE);
            p_glBindBuffer(0x8892, 0);
            p_glBindBuffer(0x8893, 0);
        }
        swap(c->dc);
    }
    QueryPerformanceCounter(&b);
    printf("%d draws: %.2f ms per frame\n", draws, (double)(b.QuadPart - a.QuadPart) * 1000 / f.QuadPart / 240);
}

int main(int argc, char **argv)
{
    HGLRC (WINAPI *create)(HDC);
    BOOL (WINAPI *make)(HDC, HGLRC), (WINAPI *swap)(HDC), (WINAPI *del)(HGLRC), (WINAPI *setfmt)(HDC, int, const PIXELFORMATDESCRIPTOR *);
    int (WINAPI *choose)(HDC, const PIXELFORMATDESCRIPTOR *);
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    const int frames = argc > 2 ? atoi(argv[2]) : 200, first = argc > 4 ? atoi(argv[4]) : 1000;
    static BYTE pixels[SIZE * SIZE * 4];
    struct context c[2];
    int i, k, errors = 0;
    GLenum e;

    pfd.cDepthBits = 24;
    lib = LoadLibraryA(argc > 1 ? argv[1] : "opengl32.dll");
    if (!lib) { printf("no wrapper\n"); return 1; }
    get_proc = (void *)GetProcAddress(lib, "wglGetProcAddress");
    create = (void *)GetProcAddress(lib, "wglCreateContext");
    make = (void *)GetProcAddress(lib, "wglMakeCurrent");
    del = (void *)GetProcAddress(lib, "wglDeleteContext");
    swap = (void *)GetProcAddress(lib, "wglSwapBuffers");
    choose = (void *)GetProcAddress(lib, "wglChoosePixelFormat");
    setfmt = (void *)GetProcAddress(lib, "wglSetPixelFormat");
    memset(c, 0, sizeof(c));
    for (i = 0; i < 2; i++)
    {
        c[i].wnd = CreateWindowA("static", "gl_thread_test", WS_POPUP | WS_VISIBLE, 20 + 300 * i, 20, SIZE, SIZE, 0, 0, 0, 0);
        c[i].dc = GetDC(c[i].wnd);
        setfmt(c[i].dc, choose(c[i].dc, &pfd), &pfd);
        c[i].rc = create(c[i].dc);
        if (!make(c[i].dc, c[i].rc)) { printf("no context\n"); return 1; }
#define G(ret, name, args) if (!(p_##name = (void *)GetProcAddress(lib, #name)) && !(p_##name = (void *)get_proc(#name))) { printf("no %s\n", #name); return 1; }
        if (!i) { GL_LIST EXT_LIST }
        seed = 77 + i;
        setup(&c[i]);
    }
    if (argc > 3 && atoi(argv[3])) { make(c[0].dc, c[0].rc); speed(&c[0], swap, atoi(argv[3])); }
    for (i = 0; i < frames; i++)
    {
        struct context *now = &c[(i / 3) % 2];
        seed = first + i;
        if (!make(now->dc, now->rc)) { printf("frame %d: context refused\n", i); return 1; }
        p_glClearColor(0.1f, 0.2f, 0.3f, 1);
        p_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (k = 0; k < 120; k++) step(now);
        while ((e = p_glGetError())) if (errors++ < 5) printf("frame %d: error %x\n", i, e);
        p_glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        printf("%d %08x\n", i, checksum(pixels, sizeof(pixels)));
        swap(now->dc);
    }
    for (i = 0; i < 2; i++) { make(NULL, NULL); del(c[i].rc); }
    printf("done\n");
    return 0;
}
