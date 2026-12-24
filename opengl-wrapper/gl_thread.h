/* MEMDC_GL_THREAD (on by default, 0 = off): OpenGL runs next to Solid Edge instead of in between (docs/frame-rate.md).
 * Included by memdc_gl.c.
 *
 * Solid Edge draws a model as thousands of small draw calls. Each one used to go through Wine into WineMetalGL and back
 * before Solid Edge could prepare the next, so a frame cost the time of both added up. Here the UI thread only writes its
 * calls into a queue, and a second thread, on which the OpenGL context is current, carries them out in the same order.
 *
 * WineMetalGL's winemetalgl.dll already collects calls that return nothing in a batch and hands it over through one
 * function pointer (its copy of Wine's __wine_unix_call_dispatcher). That pointer is replaced in memory; no file changes.
 * - A batch is copied into the queue and the UI thread goes on.
 * - A call that returns something, or that reads or writes memory of the program, waits for the queue to run empty, then
 *   runs on the second thread while the UI thread waits. SwapBuffers is such a call: no frame is ever shown later than
 *   Solid Edge believes.
 * - Exceptions: small vectors (glVertex3fv, glMaterialfv) are copied along, and draw calls whose vertices and indices come
 *   from buffer objects read no memory of the program. For that the bindings are followed per context (struct glt_arrays).
 *
 * Call numbers differ per WineMetalGL version, so they are learned at the start: each function is called once with
 * zeroes, and what arrives at the pointer is looked at and thrown away. If anything looks different from what this file
 * knows, the thread is not started and everything works as without it.
 * MEMDC_GL_THREAD_LOG=1: once per 120 frames, what the threads did (logs/start.log).
 * MEMDC_GL_THREAD_LOG=2: also which questions the UI thread waited for: call number, first parameter (glGetIntegerv: which
 * value), how often, how often the answer was not zero and not the same as the time before, and the time it waited. */
#ifndef GL_THREAD_H
#define GL_THREAD_H

#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
#include <x86intrin.h>

#define GLT_RING     (8u << 20)   /* bytes of queue, a frame takes about 1 MB */
#define GLT_CODES    8192
#define GLT_COPY_MAX 8192         /* the most that is copied along with one call */
#define GLT_RUN      65536        /* the most that runs as one batch */
#define GLT_CONTEXTS 64
#define GLT_STACK    16
#define GLT_SPIN_WORKER_US 300    /* how long each side polls before it sleeps */
#define GLT_SPIN_APP_US    100

typedef LONG (WINAPI *glt_dispatch_fn)(UINT64 handle, unsigned int code, void *args);

/* As in WineMetalGL's src/wine/include/wmgl_wine.h; checked while learning. */
struct glt_batch { UINT64 data; UINT size; };
struct glt_record { UINT code, size; };

enum glt_kind
{
    GLT_UNKNOWN,       /* wait for it */
    GLT_VALUES,        /* only values: may be queued */
    GLT_DRAW_ARRAYS, GLT_DRAW_ELEMENTS,
    /* The last parameter points to a few values, their number depending on the function (glt_fn.arg). */
    GLT_BYTES, GLT_MATERIAL, GLT_LIGHT, GLT_LIGHT_MODEL, GLT_TEX_ENV, GLT_TEX_GEN, GLT_FOG, GLT_TEX_PARAMETER, GLT_LISTS,
    GLT_DELETE_BUFFERS,
    /* What decides where a draw call reads */
    GLT_BIND_BUFFER, GLT_POINTER, GLT_ATTRIB_POINTER, GLT_ENABLE, GLT_DISABLE, GLT_ENABLE_ATTRIB, GLT_DISABLE_ATTRIB,
    GLT_CLIENT_UNIT, GLT_PUSH_CLIENT, GLT_PUSH_CLIENT_DEFAULT, GLT_POP_CLIENT, GLT_BIND_ARRAYS,
    GLT_LOSE_TRACK,    /* changes vertex arrays in a way this file does not follow */
    /* Questions the UI thread may answer itself (glt_names), and what makes the answer out of date */
    GLT_IS_TEXTURE, GLT_IS_LIST, GLT_GET_INTEGER, GLT_DELETE_TEXTURES, GLT_DELETE_LISTS
};

/* Vertex arrays, one bit each */
enum { GLT_VERTEX, GLT_NORMAL, GLT_COLOR, GLT_SECONDARY, GLT_FOG_COORD, GLT_EDGE, GLT_INDEX, GLT_TEX0, GLT_ATTRIB0 = GLT_TEX0 + 32 };
#define GLT_ATTRIBS 16

struct glt_arrays
{
    UINT64 enabled;
    UINT64 client;      /* arrays that lie, or may lie, in the program's memory */
    GLuint array_buffer, element_buffer, vao;
    UINT unit;
};

struct glt_context
{
    HGLRC rc;
    BOOL known;
    int depth;
    struct glt_arrays now, saved[GLT_STACK];
    GLbitfield saved_mask[GLT_STACK];
};

static struct
{
    BOOL want, log, any_window, ask_log;
    volatile BOOL on;
    BOOL tried, direct;   /* direct: started, but OpenGL runs on the UI thread for now (glt_choose) */
    int learning;          /* 2: glt_learn_names */
    DWORD tid, main_tid;
    HANDLE thread, wake, done;
    glt_dispatch_fn real;
    UINT64 handle;
    UINT batch_code;
    BYTE kind[GLT_CODES], arg[GLT_CODES];
    USHORT args_size[GLT_CODES];
    struct { UINT n; UINT code[4], size[4]; UINT64 handle; UINT outer; } seen;

    BYTE *ring;
    volatile LONG64 head, tail, limit;
    volatile LONG sleeping, waiting, pending, failed;
    struct { UINT code; void *args; LONG status; } call;

    struct glt_context ctx[GLT_CONTEXTS], *cur;
    BOOL answers;
    volatile LONG names_lost;   /* glt_names has to be emptied */
    GLint max_lights, max_clip_planes;
    double per_us;
    unsigned int fp_sse;    /* the UI thread's rounding and precision settings, which OpenGL calculates with */
    unsigned short fp_x87;

    struct { LONG64 frames, changes, waits, answered, queued_draws, waited_draws; UINT64 wait_time, busy, start; UINT by_code[GLT_CODES]; } st;
} glt = { .want = TRUE, .answers = TRUE, .limit = -1 };

static BOOL (WINAPI *glt_MakeCurrent)(HDC, HGLRC);
static BOOL (WINAPI *glt_DeleteContext)(HGLRC);
static BOOL (WINAPI *glt_SwapBuffers)(HDC);
static BOOL process_exiting(void);

#define GLT_NOTHING 0xffffffffu

/* ---- The second thread ---- */

static void glt_finish_call(void)
{
    InterlockedExchange(&glt.pending, 0);
    if (glt.waiting && InterlockedExchange(&glt.waiting, 0)) SetEvent(glt.done);
}

/* Runs what is queued, up to about GLT_RUN bytes. FALSE: nothing was. */
static BOOL glt_run(void)
{
    const LONG64 head = InterlockedCompareExchange64(&glt.head, 0, 0), tail = glt.tail;
    LONG64 lap = tail - tail % GLT_RING + GLT_RING, end, at;
    struct glt_batch params;
    BOOL lap_done;

    if (head == tail) return FALSE;
    lap_done = head >= lap;
    end = lap_done ? lap : head;
    if (lap_done && glt.limit >= tail && glt.limit < lap) end = glt.limit;
    for (at = tail; at < end && at - tail < GLT_RUN;) at += ((struct glt_record *)(glt.ring + at % GLT_RING))->size;
    if (at > tail)
    {
        params.data = (UINT64)(ULONG_PTR)(glt.ring + tail % GLT_RING);
        params.size = (UINT)(at - tail);
        glt.real(glt.handle, glt.batch_code, &params);
    }
    InterlockedExchange64(&glt.tail, lap_done && at >= end ? lap : at);
    return TRUE;
}

static DWORD WINAPI glt_thread(void *unused)
{
    UINT64 idle = __rdtsc(), t0;

    _mm_setcsr(glt.fp_sse);
    __asm__ volatile("fldcw %0" :: "m"(glt.fp_x87));
    for (;;)
    {
        const LONG pending = InterlockedCompareExchange(&glt.pending, 0, 0);   /* before the queue is looked at */
        BOOL worked = FALSE;

        t0 = __rdtsc();
        while (glt_run()) worked = TRUE;
        if (pending)
        {
            if (glt.call.code != GLT_NOTHING) glt.call.status = glt.real(glt.handle, glt.call.code, glt.call.args);
            worked = TRUE;
        }
        if (worked)
        {
            idle = __rdtsc();
            glt.st.busy += idle - t0;
            if (pending) glt_finish_call();
            continue;
        }
        if ((double)(__rdtsc() - idle) < GLT_SPIN_WORKER_US * glt.per_us) { _mm_pause(); continue; }
        InterlockedExchange(&glt.sleeping, 1);
        if (InterlockedCompareExchange(&glt.pending, 0, 0) || InterlockedCompareExchange64(&glt.head, 0, 0) != glt.tail)
            InterlockedExchange(&glt.sleeping, 0);
        else
            WaitForSingleObject(glt.wake, INFINITE);
        idle = __rdtsc();
    }
    return 0;
}

/* ---- The UI thread's side ---- */

static void glt_wake(void)
{
    if (glt.sleeping && InterlockedExchange(&glt.sleeping, 0)) SetEvent(glt.wake);
}

/* The second thread ended, which only happens when the process does. */
static void glt_gone(void)
{
    if (!InterlockedExchange(&glt.failed, 1) && glt.log) fprintf(stderr, "memdc_gl: the OpenGL thread is gone\n");
}

/* Runs `code` on the second thread once the queue is empty (GLT_NOTHING: only waits for that). */
static LONG glt_wait(UINT code, void *args)
{
    const UINT64 t0 = __rdtsc();
    HANDLE both[2] = { glt.done, glt.thread };

    glt.call.code = code;
    glt.call.args = args;
    glt.call.status = 0;
    InterlockedExchange(&glt.pending, 1);
    glt_wake();
    while (InterlockedCompareExchange(&glt.pending, 0, 0))
    {
        if ((double)(__rdtsc() - t0) < GLT_SPIN_APP_US * glt.per_us) { _mm_pause(); continue; }
        InterlockedExchange(&glt.waiting, 1);
        if (!InterlockedCompareExchange(&glt.pending, 0, 0)) { InterlockedExchange(&glt.waiting, 0); break; }
        if (WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) { glt_gone(); return 0; }
    }
    glt.st.waits++;
    glt.st.wait_time += __rdtsc() - t0;
    return glt.call.status;
}

/* ---- Questions answered here ----
 *
 * Before it uses a texture or a display list, Solid Edge asks whether it exists: 110 times per frame, and each time the queue
 * would have to run empty first. Once OpenGL has said yes, that stays true until the name is deleted. "No" is never kept.
 * GL_MAX_LIGHTS and GL_MAX_CLIP_PLANES, also asked again and again, never change. MEMDC_GL_THREAD_ANSWERS=0 always asks. */
#define GLT_NAMES 16384
static struct glt_name { UINT64 contexts; UINT name, kind; } glt_names[GLT_NAMES];

static struct glt_name *glt_name_at(UINT kind, UINT name)
{
    return &glt_names[(name * 2 + (kind == GLT_IS_LIST)) % GLT_NAMES];
}

/* The bit of the current context in glt_name.contexts, 0: do not use the table. */
static UINT64 glt_names_bit(void)
{
    if (!glt.answers || !glt.cur) return 0;
    if (glt.names_lost && InterlockedExchange(&glt.names_lost, 0)) memset(glt_names, 0, sizeof(glt_names));
    return (UINT64)1 << (glt.cur - glt.ctx);
}

static BOOL glt_name_known(UINT kind, UINT name)
{
    const UINT64 bit = glt_names_bit();
    const struct glt_name *n = glt_name_at(kind, name);
    return bit && n->kind == kind && n->name == name && (n->contexts & bit);
}

static void glt_name_exists(UINT kind, UINT name)
{
    const UINT64 bit = glt_names_bit();
    struct glt_name *n = glt_name_at(kind, name);
    if (n->kind != kind || n->name != name) n->contexts = 0;
    n->kind = kind;
    n->name = name;
    n->contexts |= bit;
}

/* Deleted: in every context, as they may share names. */
static void glt_name_gone(UINT kind, UINT name)
{
    struct glt_name *n = glt_name_at(kind, name);
    if (n->kind == kind && n->name == name) n->contexts = 0;
}

/* glDeleteTextures and glDeleteLists, p as for glt_follow. */
static void glt_names_deleted(UINT code, const BYTE *p, UINT size)
{
    const UINT *u = (const UINT *)p;
    UINT i;
    if (glt.kind[code] == GLT_DELETE_LISTS)
    {
        if ((int)u[1] > GLT_NAMES) InterlockedExchange(&glt.names_lost, 1);
        else for (i = 0; (int)i < (int)u[1]; i++) glt_name_gone(GLT_IS_LIST, u[0] + i);
    }
    else if (glt.kind[code] == GLT_DELETE_TEXTURES)
    {
        const GLuint *names = *(const GLuint *const *)(p + size - 8);
        for (i = 0; names && (int)i < (int)u[0]; i++) glt_name_gone(GLT_IS_TEXTURE, names[i]);
    }
}

/* Where the answer to this glGetIntegerv is kept, NULL: nowhere, it can change. */
static GLint *glt_constant(UINT code, const BYTE *p)
{
    if (!glt.answers || glt.kind[code] != GLT_GET_INTEGER) return NULL;
    switch (*(const UINT *)p)
    {
    case 0x0D31: return &glt.max_lights;
    case 0x0D32: return &glt.max_clip_planes;
    }
    return NULL;
}

/* TRUE when it was answered. */
static BOOL glt_answer_integer(UINT code, const BYTE *p)
{
    const GLint *known = glt_constant(code, p);
    GLint *to = *(GLint *const *)(p + 8);
    if (!known || !*known || !to) return FALSE;
    *to = *known;
    glt.st.answered++;
    return TRUE;
}

static void glt_learn_integer(UINT code, const BYTE *p)
{
    GLint *known = glt_constant(code, p);
    const GLint *from = *(GLint *const *)(p + 8);
    if (known && from && *from > 0) *known = *from;
}

/* MEMDC_GL_THREAD_LOG=2 */
#define GLT_ASKED 4096
static struct glt_asked { UINT code, first, n, set, changed; UINT64 last, wait; } glt_asked[GLT_ASKED];

static void glt_note_question(UINT code, const void *args, UINT64 wait)
{
    const UINT first = *(const UINT *)args;
    const ULONG_PTR at = *(const ULONG_PTR *)((const BYTE *)args + 8), here = (ULONG_PTR)&first;
    ULONG_PTR stack_end;
    UINT64 answer = ((const BYTE *)args)[4];
    UINT i = (code * 31 + first * 7) % GLT_ASKED, tries;

    __asm__("movq %%gs:8, %0" : "=r"(stack_end));
    /* The answer is behind a pointer (glGet...) when that points into this thread's stack, else in the call itself (glIs...). */
    if (!(at & 3) && at > here && at + 8 < stack_end) answer = *(const UINT64 *)at;
    for (tries = 0; tries < 64 && glt_asked[i].n && (glt_asked[i].code != code || glt_asked[i].first != first); tries++)
        i = (i + 1) % GLT_ASKED;
    if (tries == 64) return;
    if (glt_asked[i].n && glt_asked[i].last != answer) glt_asked[i].changed++;
    glt_asked[i].code = code;
    glt_asked[i].first = first;
    glt_asked[i].n++;
    glt_asked[i].set += answer != 0;
    glt_asked[i].last = answer;
    glt_asked[i].wait += wait;
}

static void glt_report_questions(void)
{
    const double ms = 1.0 / (1000.0 * glt.per_us * 120);
    int k, i;
    for (k = 0; k < 60; k++)
    {
        struct glt_asked sum = { 0 };
        int best = 0, kinds = 0;
        for (i = 1; i < GLT_ASKED; i++) if (glt_asked[i].wait > glt_asked[best].wait) best = i;
        if (!glt_asked[best].n) break;
        sum = glt_asked[best];
        /* Names (glIsTexture) are not interesting one by one: a call with many different ones gets one line. */
        for (i = 0; i < GLT_ASKED; i++) kinds += glt_asked[i].n && glt_asked[i].code == sum.code;
        if (kinds > 40)
        {
            memset(&sum, 0, sizeof(sum));
            sum.code = glt_asked[best].code;
            for (i = 0; i < GLT_ASKED; i++)
                if (glt_asked[i].n && glt_asked[i].code == sum.code)
                {
                    sum.n += glt_asked[i].n; sum.set += glt_asked[i].set; sum.changed += glt_asked[i].changed; sum.wait += glt_asked[i].wait;
                    memset(&glt_asked[i], 0, sizeof(glt_asked[i]));
                }
        }
        else memset(&glt_asked[best], 0, sizeof(glt_asked[best]));
        fprintf(stderr, "memdc_gl:   asked %u %x, %d kinds: %.1f per frame, set %.1f, changed %.1f, waited %.3f ms\n", sum.code, sum.first,
                kinds, sum.n / 120.0, sum.set / 120.0, sum.changed / 120.0, (double)sum.wait * ms);
    }
    memset(glt_asked, 0, sizeof(glt_asked));
}

/* `size` contiguous bytes at the end of the queue, not visible to the second thread before glt_publish. */
static BYTE *glt_reserve(UINT size)
{
    LONG64 head = glt.head, room = GLT_RING - head % GLT_RING;

    if (room < size)
    {
        while (head + room - glt.tail > GLT_RING) { if (glt.failed) return NULL; _mm_pause(); }
        glt.limit = head;
        head += room;
        InterlockedExchange64(&glt.head, head);
        glt_wake();
    }
    while (head + size - InterlockedCompareExchange64(&glt.tail, 0, 0) > GLT_RING)
    {
        if (glt.failed || WaitForSingleObject(glt.thread, 0) == WAIT_OBJECT_0) { glt_gone(); return NULL; }
        _mm_pause();
    }
    return glt.ring + head % GLT_RING;
}

static void glt_publish(UINT size)
{
    InterlockedExchange64(&glt.head, glt.head + size);
    glt_wake();
}

/* ---- Following the vertex arrays ---- */

static int glt_slot(const struct glt_arrays *a, GLenum array)
{
    switch (array)
    {
    case 0x8074: return GLT_VERTEX;
    case 0x8075: return GLT_NORMAL;
    case 0x8076: return GLT_COLOR;
    case 0x8077: return GLT_INDEX;
    case 0x8078: return a->unit < 32 ? GLT_TEX0 + (int)a->unit : -1;
    case 0x8079: return GLT_EDGE;
    case 0x845E: return GLT_SECONDARY;
    case 0x8457: return GLT_FOG_COORD;
    }
    return -1;
}

static void glt_forget_buffer(struct glt_arrays *a, GLuint name)
{
    if (a->array_buffer == name) a->array_buffer = 0;
    if (a->element_buffer == name) a->element_buffer = 0;
    a->client = ~(UINT64)0;
}

/* p: the call's parameters as WineMetalGL lays them out, `size` bytes. */
static void glt_follow(UINT code, const BYTE *p, UINT size)
{
    struct glt_context *c = glt.cur;
    struct glt_arrays *a;
    const UINT *u = (const UINT *)p;
    int slot = -1, i;
    UINT64 bit;

    if (glt.kind[code] >= GLT_IS_TEXTURE) { glt_names_deleted(code, p, size); return; }
    if (!c || !c->known) return;
    a = &c->now;
    switch (glt.kind[code])
    {
    case GLT_BIND_BUFFER:
        if (u[0] == 0x8892) a->array_buffer = u[1];
        else if (u[0] == 0x8893 && !a->vao) a->element_buffer = u[1];
        return;
    case GLT_DELETE_BUFFERS:
    {
        const GLuint *names = *(const GLuint *const *)(p + size - 8);
        for (i = 0; names && i < (int)u[0]; i++)
        {
            int k;
            if (!names[i]) continue;
            glt_forget_buffer(a, names[i]);
            for (k = 0; k < c->depth; k++) glt_forget_buffer(&c->saved[k], names[i]);
        }
        return;
    }
    case GLT_POINTER:
        slot = glt.arg[code];
        if (slot == GLT_TEX0) slot = glt_slot(a, 0x8078);
        break;
    case GLT_ATTRIB_POINTER:
        slot = u[0] < GLT_ATTRIBS ? GLT_ATTRIB0 + (int)u[0] : -1;
        break;
    case GLT_ENABLE: case GLT_DISABLE:
        slot = glt_slot(a, u[0]);
        break;
    case GLT_ENABLE_ATTRIB: case GLT_DISABLE_ATTRIB:
        slot = u[0] < GLT_ATTRIBS ? GLT_ATTRIB0 + (int)u[0] : -1;
        break;
    case GLT_CLIENT_UNIT:
        if (u[0] - 0x84C0u < 32) a->unit = u[0] - 0x84C0;
        return;
    case GLT_PUSH_CLIENT: case GLT_PUSH_CLIENT_DEFAULT:
        if (c->depth == GLT_STACK) { c->known = FALSE; return; }
        c->saved[c->depth] = *a;
        c->saved_mask[c->depth++] = u[0];
        if (glt.kind[code] == GLT_PUSH_CLIENT_DEFAULT && (u[0] & 2))
        {
            memset(a, 0, sizeof(*a));
            a->client = ~(UINT64)0;
        }
        return;
    case GLT_POP_CLIENT:
        if (!c->depth) { c->known = FALSE; return; }
        if (c->saved_mask[--c->depth] & 2) *a = c->saved[c->depth];
        return;
    case GLT_BIND_ARRAYS:
        a->vao = u[0];
        return;
    case GLT_LOSE_TRACK:
        c->known = FALSE;
        return;
    default:
        return;
    }
    /* Arrays of a vertex array object do not matter here: nothing is queued while one is bound. */
    if (a->vao) return;
    if (slot < 0) { if (glt.kind[code] != GLT_DISABLE && glt.kind[code] != GLT_DISABLE_ATTRIB) c->known = FALSE; return; }
    bit = (UINT64)1 << slot;
    switch (glt.kind[code])
    {
    case GLT_POINTER: case GLT_ATTRIB_POINTER:
        if (a->array_buffer) a->client &= ~bit; else a->client |= bit;
        break;
    case GLT_ENABLE: case GLT_ENABLE_ATTRIB: a->enabled |= bit; break;
    default: a->enabled &= ~bit; break;
    }
}

/* How many bytes the call's last parameter points to; 0: not known. */
static UINT glt_bytes(UINT code, const BYTE *p)
{
    const UINT *u = (const UINT *)p;
    UINT n;

    switch (glt.kind[code])
    {
    case GLT_BYTES: return glt.arg[code];
    case GLT_MATERIAL:
        switch (u[1])
        {
        case 0x1200: case 0x1201: case 0x1202: case 0x1600: case 0x1602: return 16;
        case 0x1601: return 4;
        case 0x1603: return 12;
        }
        return 0;
    case GLT_LIGHT:
        if (u[1] >= 0x1200 && u[1] <= 0x1203) return 16;
        if (u[1] == 0x1204) return 12;
        return u[1] >= 0x1205 && u[1] <= 0x1209 ? 4 : 0;
    case GLT_LIGHT_MODEL:
        if (u[0] == 0x0B53) return 16;
        return u[0] == 0x0B51 || u[0] == 0x0B52 || u[0] == 0x81F8 ? 4 : 0;
    case GLT_TEX_ENV: return u[1] == 0x2201 ? 16 : u[1] == 0x2200 ? 4 : 0;
    case GLT_TEX_GEN: return u[1] == 0x2501 || u[1] == 0x2502 ? 16 : u[1] == 0x2500 ? 4 : 0;
    case GLT_FOG: return u[0] == 0x0B66 ? 16 : u[0] >= 0x0B61 && u[0] <= 0x0B65 ? 4 : 0;
    case GLT_TEX_PARAMETER:
        if (u[1] == 0x1004) return 16;
        return (u[1] >= 0x2800 && u[1] <= 0x2803) || u[1] == 0x8072 || u[1] == 0x813C || u[1] == 0x813D ? 4 : 0;
    case GLT_DELETE_BUFFERS: return u[0] <= GLT_COPY_MAX / 4 ? u[0] * 4 : 0;
    case GLT_LISTS:
        switch (u[1])
        {
        case GL_BYTE: case GL_UNSIGNED_BYTE: n = 1; break;
        case GL_SHORT: case GL_UNSIGNED_SHORT: case 0x1407: n = 2; break;
        case 0x1408: n = 3; break;
        case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: case 0x1409: n = 4; break;
        default: return 0;
        }
        return u[0] <= GLT_COPY_MAX / 4 ? u[0] * n : 0;
    }
    return 0;
}

/* TRUE: this draw call reads nothing but buffer objects. */
static BOOL glt_draw_is_safe(UINT code)
{
    const struct glt_context *c = glt.cur;
    if (!c || !c->known || c->now.vao || (c->now.enabled & c->now.client)) return FALSE;
    return glt.kind[code] == GLT_DRAW_ARRAYS || c->now.element_buffer;
}

/* The record at `r` is the last of its batch. Copies along what it points to, if that is known: then, or when it points to
 * nothing, TRUE. r->size grows by the copy. */
static BOOL glt_last_record(struct glt_record *r)
{
    BYTE *p = (BYTE *)(r + 1);
    const UINT size = r->size - sizeof(*r);
    const void *from;
    UINT bytes;

    if (r->code >= GLT_CODES) return FALSE;
    switch (glt.kind[r->code])
    {
    case GLT_UNKNOWN: case GLT_GET_INTEGER: case GLT_DELETE_TEXTURES: return FALSE;
    case GLT_DRAW_ARRAYS: case GLT_DRAW_ELEMENTS:
        if (glt_draw_is_safe(r->code)) { glt.st.queued_draws++; return TRUE; }
        glt.st.waited_draws++;
        return FALSE;
    case GLT_BYTES: case GLT_MATERIAL: case GLT_LIGHT: case GLT_LIGHT_MODEL: case GLT_TEX_ENV: case GLT_TEX_GEN: case GLT_FOG:
    case GLT_TEX_PARAMETER: case GLT_LISTS: case GLT_DELETE_BUFFERS:
        from = *(void **)(p + size - 8);
        if (!from || !(bytes = glt_bytes(r->code, p))) return FALSE;
        memcpy(p + size, from, bytes);
        *(void **)(p + size - 8) = p + size;
        r->size += (bytes + 7) & ~7u;
        return TRUE;
    }
    return TRUE;
}

static LONG glt_batch_call(const struct glt_batch *batch)
{
    const BYTE *from = (const BYTE *)(ULONG_PTR)batch->data;
    BYTE *to = glt_reserve(batch->size + GLT_COPY_MAX + 8);
    UINT at = 0, size = batch->size;
    struct glt_record *r, *asked = NULL;
    BOOL queue = TRUE;
    UINT64 before;

    if (!to) return 0;
    memcpy(to, from, size);
    while (at < size)
    {
        r = (struct glt_record *)(to + at);
        /* Data of the call itself (glUniform4fv): behind its parameters, which point there. */
        if (r->size >= 32)
        {
            UINT64 *word = (UINT64 *)(r + 1), *stop = (UINT64 *)((BYTE *)r + r->size) - 1;
            const UINT64 old = (UINT64)(ULONG_PTR)(from + at);
            for (; word < stop; word++)
                if (*word - old > (UINT64)((BYTE *)word - (BYTE *)r) && *word - old < r->size && !(*word & 7))
                {
                    *word = *word - old + (UINT64)(ULONG_PTR)r;
                    break;
                }
        }
        if (r->code < GLT_CODES && glt.kind[r->code] > GLT_VALUES) glt_follow(r->code, (BYTE *)(r + 1), r->size - sizeof(*r));
        if (at + r->size >= size)
        {
            const UINT code = r->code;
            if (code < GLT_CODES && glt_answer_integer(code, (BYTE *)(r + 1))) { size = at; break; }
            queue = glt_last_record(r);
            if (!queue && code < GLT_CODES) { glt.st.by_code[code]++; asked = r; }
            size = at + r->size;
            break;
        }
        /* winemetalgl.dll only goes on collecting after calls that take values. */
        if (r->code < GLT_CODES && glt.kind[r->code] == GLT_UNKNOWN) glt.kind[r->code] = GLT_VALUES;
        at += r->size;
    }
    glt_publish(size);
    if (queue) return 0;
    before = glt.st.wait_time;
    glt_wait(GLT_NOTHING, NULL);
    /* Still readable: only this thread writes to the queue. */
    if (asked) glt_learn_integer(asked->code, (BYTE *)(asked + 1));
    if (asked && glt.ask_log) glt_note_question(asked->code, asked + 1, glt.st.wait_time - before);
    return 0;
}

/* A call on its own: nothing was collected before it. */
static LONG glt_single_call(UINT code, void *args)
{
    struct glt_record *r;
    const UINT kind = code < GLT_CODES ? glt.kind[code] : GLT_UNKNOWN;
    UINT64 before;
    LONG status;
    UINT size;

    if (kind == GLT_IS_TEXTURE || kind == GLT_IS_LIST)
    {
        if (glt_name_known(kind, *(UINT *)args)) { ((BYTE *)args)[4] = 1; glt.st.answered++; return 0; }
    }
    else if (kind == GLT_GET_INTEGER)
    {
        if (glt_answer_integer(code, args)) return 0;
    }
    else if (kind > GLT_VALUES)
    {
        size = glt.args_size[code];
        glt_follow(code, args, size);
        if (!(r = (struct glt_record *)glt_reserve(sizeof(*r) + size + GLT_COPY_MAX + 8))) return 0;
        r->code = code;
        r->size = sizeof(*r) + size;
        memcpy(r + 1, args, size);
        if (glt_last_record(r)) { glt_publish(r->size); return 0; }
    }
    if (code < GLT_CODES) glt.st.by_code[code]++;
    before = glt.st.wait_time;
    status = glt_wait(code, args);
    if ((kind == GLT_IS_TEXTURE || kind == GLT_IS_LIST) && ((BYTE *)args)[4]) glt_name_exists(kind, *(UINT *)args);
    if (kind == GLT_GET_INTEGER) glt_learn_integer(code, args);
    if (glt.ask_log) glt_note_question(code, args, glt.st.wait_time - before);
    return status;
}

static void glt_learn_call(UINT64 handle, UINT code, void *args);

static LONG WINAPI glt_dispatch(UINT64 handle, unsigned int code, void *args)
{
    if (GetCurrentThreadId() != glt.tid)
    {
        const LONG status = glt.real(handle, code, args);
        /* It may have deleted something. */
        if (code == glt.batch_code || (code < GLT_CODES && glt.kind[code] >= GLT_DELETE_TEXTURES)) InterlockedExchange(&glt.names_lost, 1);
        return status;
    }
    if (glt.learning) { glt_learn_call(handle, code, args); return 0; }
    if (!glt.on || glt.direct) return glt.real(handle, code, args);
    if (glt.failed || process_exiting()) return 0;
    if (code == glt.batch_code) return glt_batch_call(args);
    return glt_single_call(code, args);
}

/* ---- Learning the call numbers ---- */

struct glt_fn { const char *name; BYTE kind, arg; };
static const struct glt_fn glt_fns[] =
{
#define EACH(name, kind, arg) { name, kind, arg }, { name "ARB", kind, arg }, { name "EXT", kind, arg }
    { "glDrawArrays", GLT_DRAW_ARRAYS, 0 }, { "glDrawElements", GLT_DRAW_ELEMENTS, 0 },
    { "glDrawRangeElements", GLT_DRAW_ELEMENTS, 0 }, { "glDrawRangeElementsEXT", GLT_DRAW_ELEMENTS, 0 },
    { "glDrawElementsBaseVertex", GLT_DRAW_ELEMENTS, 0 }, { "glDrawRangeElementsBaseVertex", GLT_DRAW_ELEMENTS, 0 },
    { "glMaterialfv", GLT_MATERIAL, 0 }, { "glMaterialiv", GLT_MATERIAL, 0 },
    { "glLightfv", GLT_LIGHT, 0 }, { "glLightiv", GLT_LIGHT, 0 },
    { "glLightModelfv", GLT_LIGHT_MODEL, 0 }, { "glLightModeliv", GLT_LIGHT_MODEL, 0 },
    { "glTexEnvfv", GLT_TEX_ENV, 0 }, { "glTexEnviv", GLT_TEX_ENV, 0 },
    { "glTexGenfv", GLT_TEX_GEN, 0 }, { "glTexGeniv", GLT_TEX_GEN, 0 },
    { "glFogfv", GLT_FOG, 0 }, { "glFogiv", GLT_FOG, 0 },
    { "glTexParameterfv", GLT_TEX_PARAMETER, 0 }, { "glTexParameteriv", GLT_TEX_PARAMETER, 0 },
    { "glCallLists", GLT_LISTS, 0 }, { "glClipPlane", GLT_BYTES, 32 },
    { "glLoadMatrixf", GLT_BYTES, 64 }, { "glLoadMatrixd", GLT_BYTES, 128 },
    { "glMultMatrixf", GLT_BYTES, 64 }, { "glMultMatrixd", GLT_BYTES, 128 },
    { "glVertex2fv", GLT_BYTES, 8 }, { "glVertex3fv", GLT_BYTES, 12 }, { "glVertex4fv", GLT_BYTES, 16 },
    { "glVertex2dv", GLT_BYTES, 16 }, { "glVertex3dv", GLT_BYTES, 24 }, { "glVertex4dv", GLT_BYTES, 32 },
    { "glVertex2iv", GLT_BYTES, 8 }, { "glVertex3iv", GLT_BYTES, 12 },
    { "glVertex2sv", GLT_BYTES, 4 }, { "glVertex3sv", GLT_BYTES, 6 },
    { "glNormal3fv", GLT_BYTES, 12 }, { "glNormal3dv", GLT_BYTES, 24 }, { "glNormal3bv", GLT_BYTES, 3 },
    { "glNormal3sv", GLT_BYTES, 6 }, { "glNormal3iv", GLT_BYTES, 12 },
    { "glColor3fv", GLT_BYTES, 12 }, { "glColor4fv", GLT_BYTES, 16 }, { "glColor3dv", GLT_BYTES, 24 },
    { "glColor4dv", GLT_BYTES, 32 }, { "glColor3ubv", GLT_BYTES, 3 }, { "glColor4ubv", GLT_BYTES, 4 },
    { "glColor3bv", GLT_BYTES, 3 }, { "glColor4bv", GLT_BYTES, 4 }, { "glColor3usv", GLT_BYTES, 6 }, { "glColor4usv", GLT_BYTES, 8 },
    { "glTexCoord1fv", GLT_BYTES, 4 }, { "glTexCoord2fv", GLT_BYTES, 8 }, { "glTexCoord3fv", GLT_BYTES, 12 },
    { "glTexCoord4fv", GLT_BYTES, 16 }, { "glTexCoord2dv", GLT_BYTES, 16 }, { "glTexCoord3dv", GLT_BYTES, 24 },
    { "glRasterPos2fv", GLT_BYTES, 8 }, { "glRasterPos3fv", GLT_BYTES, 12 }, { "glRasterPos4fv", GLT_BYTES, 16 },
    { "glRasterPos2dv", GLT_BYTES, 16 }, { "glRasterPos3dv", GLT_BYTES, 24 }, { "glRasterPos4dv", GLT_BYTES, 32 },
    EACH("glMultiTexCoord2fv", GLT_BYTES, 8), EACH("glMultiTexCoord3fv", GLT_BYTES, 12), EACH("glMultiTexCoord4fv", GLT_BYTES, 16),
    EACH("glBindBuffer", GLT_BIND_BUFFER, 0), EACH("glDeleteBuffers", GLT_DELETE_BUFFERS, 0),
    { "glVertexPointer", GLT_POINTER, GLT_VERTEX }, { "glNormalPointer", GLT_POINTER, GLT_NORMAL },
    { "glColorPointer", GLT_POINTER, GLT_COLOR }, { "glIndexPointer", GLT_POINTER, GLT_INDEX },
    { "glEdgeFlagPointer", GLT_POINTER, GLT_EDGE }, { "glTexCoordPointer", GLT_POINTER, GLT_TEX0 },
    EACH("glSecondaryColorPointer", GLT_POINTER, GLT_SECONDARY), EACH("glFogCoordPointer", GLT_POINTER, GLT_FOG_COORD),
    EACH("glVertexAttribPointer", GLT_ATTRIB_POINTER, 0), EACH("glVertexAttribIPointer", GLT_ATTRIB_POINTER, 0),
    EACH("glVertexAttribLPointer", GLT_ATTRIB_POINTER, 0),
    { "glEnableClientState", GLT_ENABLE, 0 }, { "glDisableClientState", GLT_DISABLE, 0 },
    EACH("glEnableVertexAttribArray", GLT_ENABLE_ATTRIB, 0), EACH("glDisableVertexAttribArray", GLT_DISABLE_ATTRIB, 0),
    EACH("glClientActiveTexture", GLT_CLIENT_UNIT, 0),
    { "glPushClientAttrib", GLT_PUSH_CLIENT, 0 }, { "glPopClientAttrib", GLT_POP_CLIENT, 0 },
    { "glPushClientAttribDefaultEXT", GLT_PUSH_CLIENT_DEFAULT, 0 },
    { "glBindVertexArray", GLT_BIND_ARRAYS, 0 }, { "glBindVertexArrayAPPLE", GLT_BIND_ARRAYS, 0 },
    { "glBindVertexArrayOES", GLT_BIND_ARRAYS, 0 },
    { "glGetIntegerv", GLT_GET_INTEGER, 0 }, { "glDeleteTextures", GLT_DELETE_TEXTURES, 0 },
    { "glDeleteTexturesEXT", GLT_DELETE_TEXTURES, 0 }, { "glDeleteLists", GLT_DELETE_LISTS, 0 },
#undef EACH
#define LOST(name) { name, GLT_LOSE_TRACK, 0 }
    LOST("glInterleavedArrays"), LOST("glVertexPointerEXT"), LOST("glNormalPointerEXT"), LOST("glColorPointerEXT"),
    LOST("glTexCoordPointerEXT"), LOST("glIndexPointerEXT"), LOST("glEdgeFlagPointerEXT"), LOST("glMultiTexCoordPointerEXT"),
    LOST("glClientAttribDefaultEXT"), LOST("glEnableClientStateIndexedEXT"), LOST("glEnableClientStateiEXT"),
    LOST("glDisableClientStateIndexedEXT"), LOST("glDisableClientStateiEXT"), LOST("glVertexAttribPointerNV"),
    LOST("glBindVertexBuffer"), LOST("glBindVertexBuffers"), LOST("glVertexAttribBinding"),
    LOST("glVertexAttribFormat"), LOST("glVertexAttribIFormat"), LOST("glVertexAttribLFormat"),
    LOST("glVertexPointerListIBM"), LOST("glNormalPointerListIBM"), LOST("glColorPointerListIBM"),
    LOST("glTexCoordPointerListIBM"), LOST("glVariantPointerEXT"), LOST("glVertexWeightPointerEXT"), LOST("glWeightPointerARB"),
    LOST("glMatrixIndexPointerARB"), LOST("glTangentPointerEXT"), LOST("glBinormalPointerEXT"),
    LOST("glElementPointerATI"), LOST("glElementPointerAPPLE"), LOST("glEnableVertexArrayEXT"), LOST("glDisableVertexArrayEXT"),
    LOST("glEnableVertexArrayAttribEXT"), LOST("glVertexArrayVertexOffsetEXT"), LOST("glVertexArrayNormalOffsetEXT"),
    LOST("glVertexArrayColorOffsetEXT"), LOST("glVertexArrayTexCoordOffsetEXT"), LOST("glVertexArrayMultiTexCoordOffsetEXT"),
    LOST("glVertexArrayVertexAttribOffsetEXT"), LOST("glVertexArrayElementBuffer"), LOST("glVertexArrayVertexBuffer"),
    LOST("glVertexArrayVertexBuffers"),
#undef LOST
};
#define GLT_FNS (sizeof(glt_fns) / sizeof(glt_fns[0]))
typedef void (WINAPI *glt_any_fn)(UINT64, UINT64, UINT64, UINT64, UINT64, UINT64, UINT64);

#define GLT_TEST_NAME 0x5a5a5a5au

static void glt_see(UINT code, UINT size)
{
    if (glt.seen.n < 4) { glt.seen.code[glt.seen.n] = code; glt.seen.size[glt.seen.n] = size; }
    glt.seen.n++;
}

static void glt_learn_call(UINT64 handle, UINT code, void *args)
{
    const struct glt_batch *batch = args;
    const BYTE *data;
    UINT at;

    if (glt.learning == 2)   /* glt_learn_names */
    {
        glt.seen.code[0] = code;
        glt.seen.n++;
        if (*(UINT *)args == GLT_TEST_NAME) ((BYTE *)args)[4] = 1; else glt.seen.n = 99;
        return;
    }
    glt.seen.handle = handle;
    glt.seen.outer = code;
    if (glt.batch_code && code != glt.batch_code) { glt.seen.n = 99; return; }
    /* While learning at least two calls are always collected: this is the batch. */
    data = (const BYTE *)(ULONG_PTR)batch->data;
    for (at = 0; at + sizeof(struct glt_record) <= batch->size && glt.seen.n < 99;)
    {
        const struct glt_record *r = (const struct glt_record *)(data + at);
        if (r->size < sizeof(*r) || r->size > batch->size - at || (r->size & 7) || r->code >= GLT_CODES) { glt.seen.n = 99; return; }
        glt_see(r->code, r->size - sizeof(*r));
        at += r->size;
    }
}

/* glIsTexture and glIsList are never collected and answer in their parameters. Without them the questions go to OpenGL. */
static void glt_learn_names(HMODULE gl)
{
    static const struct { const char *name; BYTE kind; } fns[] = { { "glIsTexture", GLT_IS_TEXTURE }, { "glIsList", GLT_IS_LIST } };
    UINT i;
    for (i = 0; i < 2; i++)
    {
        GLboolean (APIENTRY *is)(GLuint) = (void *)GetProcAddress(gl, fns[i].name);
        GLboolean yes;
        if (!is) continue;
        glt.seen.n = 0;
        glt.learning = 2;
        yes = is(GLT_TEST_NAME);
        glt.learning = FALSE;
        if (yes == 1 && glt.seen.n == 1 && glt.seen.code[0] < GLT_CODES && glt.seen.code[0] != glt.batch_code && !glt.kind[glt.seen.code[0]])
            glt.kind[glt.seen.code[0]] = fns[i].kind;
        else if (glt.log) fprintf(stderr, "memdc_gl: OpenGL thread: %s is always asked\n", fns[i].name);
    }
}

static BOOL glt_learn(PROC (WINAPI *get_proc)(const char *), HMODULE gl)
{
    static PROC procs[GLT_FNS];
    void (APIENTRY *flush)(void) = (void *)GetProcAddress(gl, "glFlush");
    void (APIENTRY *depth_mask)(GLboolean) = (void *)GetProcAddress(gl, "glDepthMask");
    void (APIENTRY *line_width)(GLfloat) = (void *)GetProcAddress(gl, "glLineWidth");
    UINT i, first, last, found = 0;
    BOOL ok;

    if (!flush || !depth_mask || !line_width) return FALSE;
    for (i = 0; i < GLT_FNS; i++)
        if (!(procs[i] = (PROC)GetProcAddress(gl, glt_fns[i].name))) procs[i] = get_proc(glt_fns[i].name);
    flush();
    glt.learning = TRUE;
    memset(&glt.seen, 0, sizeof(glt.seen));
    depth_mask(0);
    line_width(0);
    flush();
    ok = glt.seen.n == 3 && glt.seen.size[0] == 8 && glt.seen.size[1] == 8 && glt.seen.outer;
    first = glt.seen.code[0];
    last = glt.seen.code[2];
    glt.batch_code = glt.seen.outer;
    glt.handle = glt.seen.handle;
    ok = ok && first != glt.seen.code[1] && first != last && first > glt.batch_code && last > glt.batch_code;
    for (i = 0; ok && i < GLT_FNS; i++)
    {
        if (!procs[i]) continue;
        glt.seen.n = 0;
        depth_mask(0);
        ((glt_any_fn)procs[i])(0, 0, 0, 0, 0, 0, 0);
        /* Calls that only take values are still waiting; the others were passed on already. */
        if (!glt.seen.n) flush();
        ok = glt.seen.n >= 2 && glt.seen.n <= 3 && glt.seen.code[0] == first && glt.seen.code[1] != first &&
             (glt.seen.n == 2 || glt.seen.code[2] == last) && glt.seen.size[1] <= 256;
        if (!ok) break;
        /* Names may share a number only when they mean the same. */
        if (glt.kind[glt.seen.code[1]] && (glt.kind[glt.seen.code[1]] != glt_fns[i].kind || glt.arg[glt.seen.code[1]] != glt_fns[i].arg)) ok = FALSE;
        glt.kind[glt.seen.code[1]] = glt_fns[i].kind;
        glt.arg[glt.seen.code[1]] = glt_fns[i].arg;
        glt.args_size[glt.seen.code[1]] = (USHORT)glt.seen.size[1];
        found++;
    }
    glt.learning = FALSE;
    if (ok) glt_learn_names(gl);
    if (!ok) fprintf(stderr, "memdc_gl: OpenGL thread not used, unexpected call layout (%s, %u calls)\n",
                     i < GLT_FNS ? glt_fns[i].name : "start", glt.seen.n);
    else if (glt.log) fprintf(stderr, "memdc_gl: OpenGL thread: %u functions learned, batch %u\n", found, glt.batch_code);
    return ok;
}

/* ---- Contexts ---- */

/* Reads where the current context stands; the pointers themselves count as the program's memory until they are set again. */
static void glt_adopt(struct glt_context *c)
{
    static GLboolean (APIENTRY *is_enabled)(GLenum);
    static void (APIENTRY *client_active)(GLenum);
    static void (APIENTRY *get_attrib)(GLuint, GLenum, GLint *);
    static void (APIENTRY *get)(GLenum, GLint *);
    static const struct { GLenum cap; BYTE slot; } arrays[] =
    {
        { 0x8074, GLT_VERTEX }, { 0x8075, GLT_NORMAL }, { 0x8076, GLT_COLOR }, { 0x8077, GLT_INDEX }, { 0x8079, GLT_EDGE },
        { 0x845E, GLT_SECONDARY }, { 0x8457, GLT_FOG_COORD }
    };
    struct glt_arrays *a = &c->now;
    GLint v, units = 1, unit = 0, i;

    if (!get)
    {
        is_enabled = (void *)GetProcAddress(real, "glIsEnabled");
        client_active = (void *)r_GetProcAddress("glClientActiveTexture");
        get_attrib = (void *)r_GetProcAddress("glGetVertexAttribiv");
        get = (void *)GetProcAddress(real, "glGetIntegerv");
    }
    memset(a, 0, sizeof(*a));
    c->depth = 0;
    c->known = FALSE;
    if (!is_enabled || !client_active || !get_attrib || !get) return;
    a->client = ~(UINT64)0;
    v = 0; get(0x85B5, &v); a->vao = v;
    if (a->vao) return;   /* its arrays hide those of the context: next time */
    v = 0; get(0x8894, &v); a->array_buffer = v;
    v = 0; get(0x8895, &v); a->element_buffer = v;
    get(0x84E1, &unit);
    get(0x8871, &units);
    for (i = 0; i < (int)(sizeof(arrays) / sizeof(arrays[0])); i++)
        if (is_enabled(arrays[i].cap)) a->enabled |= (UINT64)1 << arrays[i].slot;
    for (i = 0; i < min(units, 32); i++)
    {
        client_active(0x84C0 + i);
        if (is_enabled(0x8078)) a->enabled |= (UINT64)1 << (GLT_TEX0 + i);
    }
    client_active(unit);
    a->unit = unit - 0x84C0u < 32 ? unit - 0x84C0 : 0;
    for (i = 0; i < GLT_ATTRIBS; i++)
    {
        v = 0; get_attrib(i, 0x8622, &v);
        if (v) a->enabled |= (UINT64)1 << (GLT_ATTRIB0 + i);
    }
    c->known = TRUE;
}

static struct glt_context *glt_find(HGLRC rc, BOOL add)
{
    int i, empty = -1;
    for (i = 0; i < GLT_CONTEXTS; i++)
    {
        if (rc && glt.ctx[i].rc == rc) return &glt.ctx[i];
        if (!glt.ctx[i].rc && empty < 0) empty = i;
    }
    if (!add || empty < 0) return NULL;
    memset(&glt.ctx[empty], 0, sizeof(glt.ctx[empty]));
    glt.ctx[empty].rc = rc;
    return &glt.ctx[empty];
}

/* winemetalgl.dll's copy of the pointer to Wine's dispatcher. Exactly one, or it is not touched. */
static glt_dispatch_fn *glt_find_pointer(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    BYTE *base = (BYTE *)GetModuleHandleW(L"winemetalgl.dll");
    void **exported = (void **)GetProcAddress(ntdll, "__wine_unix_call_dispatcher"), **found = NULL;
    IMAGE_NT_HEADERS *nt;
    IMAGE_SECTION_HEADER *s;
    UINT i, k;

    if (!base || !exported || !*exported) return NULL;
    nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    s = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        void **p = (void **)(base + s[i].VirtualAddress);
        if (!(s[i].Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        for (k = 0; k < s[i].Misc.VirtualSize / sizeof(void *); k++)
            if (p[k] == *exported) { if (found) return NULL; found = &p[k]; }
    }
    return (glt_dispatch_fn *)found;
}

/* Called with the context current on this thread, before it has drawn with it through the queue. */
static void glt_start(HDC hdc, HGLRC rc)
{
    HWND wnd = hdc ? WindowFromDC(hdc) : NULL;
    glt_dispatch_fn *slot;
    LARGE_INTEGER freq, a, b;
    UINT64 t;

    if (!glt.want || glt.tried || !rc || !wnd || !is_wmgl) return;
    /* Only the thread that draws the model: the program's first one. At its start Solid Edge also looks at what OpenGL can do
     * on a helper thread, with a visible window of its own. */
    if (GetCurrentThreadId() != glt.main_tid ||
        (!glt.any_window && (GetWindowThreadProcessId(wnd, NULL) != glt.main_tid || !IsWindowVisible(GetAncestor(wnd, GA_ROOT)))))
    {
        static LONG told;
        if (glt.log && InterlockedIncrement(&told) <= 10)
            fprintf(stderr, "memdc_gl: OpenGL thread: not for this window yet (thread %lx of %lx, window of %lx, visible %d)\n",
                    GetCurrentThreadId(), glt.main_tid, GetWindowThreadProcessId(wnd, NULL), IsWindowVisible(GetAncestor(wnd, GA_ROOT)));
        return;
    }
    glt.tried = TRUE;
    if (!(slot = glt_find_pointer()))
    {
        fprintf(stderr, "memdc_gl: OpenGL thread not used, winemetalgl.dll looks different\n");
        return;
    }
    glt.tid = GetCurrentThreadId();
    glt.real = *slot;
    InterlockedExchangePointer((void *volatile *)slot, (void *)glt_dispatch);
    if (!glt_learn(r_GetProcAddress, real)) goto off;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&a);
    t = __rdtsc();
    do QueryPerformanceCounter(&b); while ((b.QuadPart - a.QuadPart) * 1000 < freq.QuadPart);
    glt.per_us = (double)(__rdtsc() - t) * (double)freq.QuadPart / ((double)(b.QuadPart - a.QuadPart) * 1e6);
    glt.ring = VirtualAlloc(NULL, GLT_RING, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    glt.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    glt.done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!glt.ring || !glt.wake || !glt.done || !(glt_MakeCurrent)(NULL, NULL)) goto off;
    glt.fp_sse = _mm_getcsr() & ~0x3fu;   /* without the flags of past calculations */
    __asm__ volatile("fnstcw %0" : "=m"(glt.fp_x87));
    if (!(glt.thread = CreateThread(NULL, 0, glt_thread, NULL, 0, NULL))) { glt_MakeCurrent(hdc, rc); goto off; }
    glt.st.start = __rdtsc();
    glt.on = TRUE;
    if (!glt_MakeCurrent(hdc, rc)) fprintf(stderr, "memdc_gl: OpenGL thread: context refused\n");
    if (glt.log) { fprintf(stderr, "memdc_gl: OpenGL thread started\n"); fflush(stderr); }
    return;
off:
    InterlockedExchangePointer((void *volatile *)slot, (void *)glt.real);
}

/* After every successful change of context, however it was made. */
static BOOL glt_switched(HDC hdc, HGLRC rc)
{
    if (!glt.on) glt_start(hdc, rc);
    if (!glt.on) return TRUE;
    if (GetCurrentThreadId() != glt.tid)
    {
        /* Another thread may change its arrays: look again when it comes back. */
        struct glt_context *c = rc ? glt_find(rc, FALSE) : NULL;
        if (c) c->known = FALSE;
        return TRUE;
    }
    if (!glt.cur || glt.cur->rc != rc) glt.cur = rc ? glt_find(rc, TRUE) : NULL;
    if (glt.cur && !glt.cur->known && !glt.direct) glt_adopt(glt.cur);
    return TRUE;
}

/* Drawings for a window go through the queue. Drafts and sketches are drawn into a bitmap in memory (a hidden window here):
 * few calls, each drawing read back at once, so the UI thread would only wait. Those run on the UI thread, as without the
 * second thread. Called before a context becomes current; the one before it is released on the thread it was used on. */
static BOOL glt_choose(HDC hdc, HGLRC rc)
{
    HWND wnd;
    BOOL direct;
    int i;

    if (!glt.on || !rc || GetCurrentThreadId() != glt.tid) return FALSE;
    wnd = hdc ? WindowFromDC(hdc) : NULL;
    direct = !wnd || (!glt.any_window && !IsWindowVisible(GetAncestor(wnd, GA_ROOT)));
    if (direct == glt.direct || !glt_MakeCurrent(NULL, NULL)) return FALSE;
    glt.direct = direct;
    /* What changes from here on is not followed. */
    if (direct)
    {
        for (i = 0; i < GLT_CONTEXTS; i++) glt.ctx[i].known = FALSE;
        InterlockedExchange(&glt.names_lost, 1);
    }
    glt.st.changes++;
    return TRUE;
}

/* The new context was refused: the one before it stays current, as without the second thread. */
static void glt_choose_back(HDC hdc, HGLRC rc)
{
    const DWORD error = GetLastError();
    if (rc)
    {
        glt_choose(hdc, rc);
        if (glt_MakeCurrent(hdc, rc)) glt_switched(hdc, rc);
    }
    SetLastError(error);
}

static BOOL WINAPI glt_make_current(HDC hdc, HGLRC rc)
{
    const HDC old_dc = r_GetCurrentDC();
    const HGLRC old_rc = r_GetCurrentContext();
    const BOOL moved = glt_choose(hdc, rc);
    if (glt_MakeCurrent(hdc, rc)) return glt_switched(hdc, rc);
    if (moved) glt_choose_back(old_dc, old_rc);
    return FALSE;
}

static BOOL (WINAPI *glt_MakeContextCurrent)(HDC, HDC, HGLRC);
static BOOL WINAPI glt_make_context_current(HDC draw, HDC read, HGLRC rc)
{
    const HDC old_dc = r_GetCurrentDC();
    const HGLRC old_rc = r_GetCurrentContext();
    const BOOL moved = glt_choose(draw, rc);
    if (glt_MakeContextCurrent(draw, read, rc)) return glt_switched(draw, rc);
    if (moved) glt_choose_back(old_dc, old_rc);
    return FALSE;
}

static PROC glt_proc(const char *name, PROC p)
{
    if (!glt.want || !p || (strcmp(name, "wglMakeContextCurrentARB") && strcmp(name, "wglMakeContextCurrentEXT"))) return p;
    glt_MakeContextCurrent = (void *)p;
    return (PROC)glt_make_context_current;
}

static BOOL WINAPI glt_delete_context(HGLRC rc)
{
    struct glt_context *c = rc ? glt_find(rc, FALSE) : NULL;
    BOOL ok = glt_DeleteContext(rc);
    InterlockedExchange(&glt.names_lost, 1);
    if (c && ok)
    {
        if (glt.cur == c) glt.cur = NULL;
        c->known = FALSE;
        c->rc = NULL;
    }
    return ok;
}

static void glt_report(void)
{
    const double ms = 1.0 / (1000.0 * glt.per_us * 120);
    const UINT64 now = __rdtsc();
    int i, k;

    fprintf(stderr, "memdc_gl: OpenGL thread: %.2f ms/frame, OpenGL %.2f, waited %.2f in %.1f waits, answered %.1f, draws %.0f queued %.1f waited, %d changes of thread;",
            (double)(now - glt.st.start) * ms, (double)glt.st.busy * ms, (double)glt.st.wait_time * ms, glt.st.waits / 120.0, glt.st.answered / 120.0,
            glt.st.queued_draws / 120.0, glt.st.waited_draws / 120.0, (int)glt.st.changes);
    for (k = 0; k < 10; k++)
    {
        int best = 0;
        for (i = 1; i < GLT_CODES; i++) if (glt.st.by_code[i] > glt.st.by_code[best]) best = i;
        if (!glt.st.by_code[best]) break;
        fprintf(stderr, " %d x%.1f", best, glt.st.by_code[best] / 120.0);
        glt.st.by_code[best] = 0;
    }
    fprintf(stderr, "\n");
    if (glt.ask_log) glt_report_questions();
    memset(&glt.st, 0, sizeof(glt.st));
    glt.st.start = __rdtsc();
}

static BOOL WINAPI glt_swap_buffers(HDC hdc)
{
    BOOL ok = glt_SwapBuffers(hdc);
    if (glt.on && GetCurrentThreadId() == glt.tid && ++glt.st.frames >= 120)
    {
        if (glt.log) glt_report();
        else memset(&glt.st, 0, sizeof(glt.st));
    }
    return ok;
}

/* The wrapper's own pointers go through here, whichever part of it uses them. */
static void glt_init(void)
{
    const char *on = getenv("MEMDC_GL_THREAD"), *log = getenv("MEMDC_GL_THREAD_LOG");
    const char *answers = getenv("MEMDC_GL_THREAD_ANSWERS");
    glt.answers = !(answers && *answers == '0');
    glt.want = !(on && *on == '0');
    glt.any_window = on && *on == '2';   /* for tests, whose windows are hidden */
    glt.log = log && *log && *log != '0';
    glt.ask_log = log && *log == '2';
    if (!glt.want) return;
    glt.main_tid = GetCurrentThreadId();   /* DllMain: Edge.exe's first thread loads the wrapper */
    glt_MakeCurrent = r_MakeCurrent;
    glt_DeleteContext = r_DeleteContext;
    glt_SwapBuffers = r_SwapBuffers;
    r_MakeCurrent = glt_make_current;
    r_DeleteContext = glt_delete_context;
    r_SwapBuffers = glt_swap_buffers;
}

#endif
