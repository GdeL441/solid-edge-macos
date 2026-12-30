/* OpenImageDenoise.dll for KeyShot: KeyShot's own library does everything except running the standard filter ("RT", HDR colours),
 * which is done on the Mac's GPU by the denoiser helper. KeyShot's final pictures use a filter of its own, "PD": it runs the
 * standard one twice, the second time with noise "rnd" added, and a small network mixes some of the picture as it came back in,
 * by its variance "m2". Here the standard filter runs once instead; KSGPU_FINAL_OWN = 1 leaves "PD" to KeyShot's own library. Any
 * other filter, setting or picture format, and any failure of the helper, goes to KeyShot's own library, so a picture is never
 * lost. That library is reached under another name, as the copy ksgpu-own-oidn.dll in KSGPU_DIR, because Wine puts this one in
 * place of every OpenImageDenoise.dll (a link would be taken for the same file). oidn_exports.h (made by build.sh) lists its
 * functions; the ones not written here jump straight to it. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "ksgpu.h"
#define API __declspec(dllexport)
#define SAY(...)                                \
    do                                          \
    {                                           \
        fprintf(stderr, "ksgpu: " __VA_ARGS__); \
        fputc('\n', stderr);                    \
        fflush(stderr);                         \
    } while (0)
typedef unsigned char (*progress_fn)(void *, double);

#define X(n) I_##n,

enum
{

#include "oidn_exports.h"
    COUNT
};
#undef X
#define X(n) #n,
static const char *const names[] = {
#include "oidn_exports.h"
};
#undef X
extern void *oidn_table[COUNT];
void *oidn_table[COUNT];
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

static uint64_t missing(void) { return 0; }

static void setting(const char *name, char *out, DWORD size)
{
    DWORD n = size;
    *out = 0;
    if (GetEnvironmentVariableA(name, out, size)) return;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\KeyShotGpu", name, RRF_RT_REG_SZ, NULL, out, &n)) *out = 0;
}

static BOOL CALLBACK load(INIT_ONCE *o, void *p, void **x)
{
    char dir[900], path[1000];
    int i;
    HMODULE m, self = NULL;
    setting("KSGPU_DIR", dir, sizeof(dir));
    snprintf(path, sizeof(path), "Z:%s/ksgpu-own-oidn.dll", dir);
    for (i = 0; path[i]; i++)
        if (path[i] == '/') path[i] = '\\';
    if (!(m = LoadLibraryA(path))) SAY("ERROR KeyShot's own Open Image Denoise was not found: %s (%lu)", path, GetLastError());
    GetModuleHandleExA(6, (const char *)load, &self);
    /* never call ourselves */
    if (m && m == self)
    {
        SAY("ERROR KeyShot's own Open Image Denoise was not found: Wine gave this library itself");
        m = NULL;
    }
    for (i = 0; i < COUNT; i++)
        if (!m || !(oidn_table[i] = (void *)GetProcAddress(m, names[i]))) oidn_table[i] = (void *)missing;
    return TRUE;
}

void oidn_load(void) { InitOnceExecuteOnce(&once, load, NULL, NULL); }

#define OWN(n, type) (oidn_load(), (type)oidn_table[I_##n])

/* ---- what is known about each filter */
struct pic
{
    char *mem;
    size_t w, h, pixel, row;
    int format;
};

struct filter
{
    struct filter *next;
    void *own, *dev;
    int refs, rt, pd, samples, other, hdr, clean, quality, commit;
    float blend;
    struct pic color, albedo, normal, out;
    progress_fn progress;
    void *user;
};
static struct filter *filters;
static SRWLOCK guard = SRWLOCK_INIT;
static void *devs[64];
static LONG failed[64];
static char failure[64][256];
static int ndevs; /* failed: an error of ours that KeyShot has not asked for yet */

static struct filter *find(void *own)
{
    struct filter *f;
    AcquireSRWLockShared(&guard);
    for (f = filters; f && f->own != own; f = f->next);
    ReleaseSRWLockShared(&guard);
    return f;
}

API void *oidnNewDevice(int type)
{
    void *d = OWN(oidnNewDevice, void *(*)(int))(type);
    int i;
    if (d && (type == 0 || type == 1))
    {
        AcquireSRWLockExclusive(&guard);
        for (i = 0; i < ndevs && devs[i] != d; i++);
        if (i < 64)
        {
            devs[i] = d;
            failed[i] = 0;
            if (i == ndevs) ndevs++;
        }
        ReleaseSRWLockExclusive(&guard);
    }
    return d;
}

static int device(void *d)
{
    int i;
    for (i = 0; i < ndevs; i++)
        if (devs[i] == d) return i;
    return -1;
}

static void fail(void *d, int e, const char *text)
{
    int i = device(d);
    if (i >= 0)
    {
        snprintf(failure[i], sizeof(failure[i]), "%s", text ? text : "");
        InterlockedExchange(&failed[i], e);
    }
}

/* ---- one picture at a time is worked on in the background; everything that looks at its result or changes its input waits for
 * it */
static HANDLE job;
static DWORD job_id;
static SRWLOCK jobs = SRWLOCK_INIT;

/* with jobs held */
static void settled(void)
{
    if (job)
    {
        WaitForSingleObject(job, INFINITE);
        CloseHandle(job);
        job = NULL;
    }
}

static void settle(void)
{
    if (job_id == GetCurrentThreadId()) return;
    AcquireSRWLockExclusive(&jobs);
    settled();
    ReleaseSRWLockExclusive(&jobs);
}

API void oidnSyncDevice(void *d)
{
    settle();
    OWN(oidnSyncDevice, void (*)(void *))(d);
}

API void oidnReleaseDevice(void *d)
{
    settle();
    OWN(oidnReleaseDevice, void (*)(void *))(d);
}

API void oidnReleaseBuffer(void *b)
{
    settle();
    OWN(oidnReleaseBuffer, void (*)(void *))(b);
}

API void oidnReadBuffer(void *b, size_t at, size_t n, void *to)
{
    settle();
    OWN(oidnReadBuffer, void (*)(void *, size_t, size_t, void *))(b, at, n, to);
}

API void oidnReadBufferAsync(void *b, size_t at, size_t n, void *to)
{
    settle();
    OWN(oidnReadBufferAsync, void (*)(void *, size_t, size_t, void *))(b, at, n, to);
}

API void oidnWriteBuffer(void *b, size_t at, size_t n, const void *from)
{
    settle();
    OWN(oidnWriteBuffer, void (*)(void *, size_t, size_t, const void *))(b, at, n, from);
}

API void oidnWriteBufferAsync(void *b, size_t at, size_t n, const void *from)
{
    settle();
    OWN(oidnWriteBufferAsync, void (*)(void *, size_t, size_t, const void *))(b, at, n, from);
}

API int oidnGetDeviceError(void *d, const char **text)
{
    settle();
    int e = OWN(oidnGetDeviceError, int (*)(void *, const char **))(d, text), i = device(d);
    if (!e && i >= 0 && (e = InterlockedExchange(&failed[i], 0)) && text) *text = failure[i];
    return e;
}

API void *oidnNewFilter(void *dev, const char *type)
{
    void *own = OWN(oidnNewFilter, void *(*)(void *, const char *))(dev, type);
    struct filter *f;
    if (!own || !(f = calloc(1, sizeof(*f)))) return own;
    f->own = own;
    f->dev = dev;
    f->refs = 1;
    f->blend = 1;
    f->rt = !strcmp(type, "RT") && device(dev) >= 0;
    f->pd = !strcmp(type, "PD") && device(dev) >= 0;
    AcquireSRWLockExclusive(&guard);
    f->next = filters;
    filters = f;
    ReleaseSRWLockExclusive(&guard);
    return own;
}

API void oidnRetainFilter(void *own)
{
    struct filter *f = find(own);
    if (f) InterlockedIncrement((LONG *)&f->refs);
    OWN(oidnRetainFilter, void (*)(void *))(own);
}

API void oidnReleaseFilter(void *own)
{
    struct filter *f, **at;
    settle();
    f = find(own);
    if (f && !InterlockedDecrement((LONG *)&f->refs))
    {
        AcquireSRWLockExclusive(&guard);
        for (at = &filters; *at != f; at = &(*at)->next);
        *at = f->next;
        ReleaseSRWLockExclusive(&guard);
        free(f);
    }
    OWN(oidnReleaseFilter, void (*)(void *))(own);
}

static void picture(void *own, const char *name, char *mem, int format, size_t w, size_t h, size_t pixel, size_t row)
{
    struct filter *f;
    struct pic *p;
    settle();
    f = find(own);
    if (!f) return;
    if (f->pd && (!strcmp(name, "m2") || !strcmp(name, "rnd"))) return;
    p = !strcmp(name, f->pd ? "hdr" : "color") ? &f->color
        : !strcmp(name, "albedo")              ? &f->albedo
        : !strcmp(name, "normal")              ? &f->normal
        : !strcmp(name, "output")              ? &f->out
                                               : NULL;
    if (!p)
    {
        if (mem) f->other = 1;
        return;
    }
    p->mem = mem;
    p->format = format;
    p->w = w;
    p->h = h;
    p->pixel = pixel ? pixel : 12;
    p->row = row ? row : w * p->pixel;
}

API void oidnSetFilterImage(
    void *own, const char *name, void *buffer, int format, size_t w, size_t h, size_t offset, size_t pixel, size_t row)
{
    char *m = buffer ? OWN(oidnGetBufferData, char *(*)(void *))(buffer) : NULL;
    struct filter *f = find(own);
    if (buffer && !m && f) f->other = 1;
    OWN(oidnSetFilterImage, void (*)(void *, const char *, void *, int, size_t, size_t, size_t, size_t, size_t))(
        own, name, buffer, format, w, h, offset, pixel, row);
    picture(own, name, m ? m + offset : NULL, format, w, h, pixel, row);
}

API void oidnSetSharedFilterImage(
    void *own, const char *name, void *mem, int format, size_t w, size_t h, size_t offset, size_t pixel, size_t row)
{
    OWN(oidnSetSharedFilterImage, void (*)(void *, const char *, void *, int, size_t, size_t, size_t, size_t, size_t))(
        own, name, mem, format, w, h, offset, pixel, row);
    picture(own, name, mem ? (char *)mem + offset : NULL, format, w, h, pixel, row);
}

API void oidnUnsetFilterImage(void *own, const char *name)
{
    OWN(oidnUnsetFilterImage, void (*)(void *, const char *))(own, name);
    picture(own, name, NULL, 0, 0, 0, 0, 0);
}

API void oidnSetSharedFilterData(void *own, const char *name, void *mem, size_t n)
{
    struct filter *f = find(own);
    if (f) f->other = 1;
    OWN(oidnSetSharedFilterData, void (*)(void *, const char *, void *, size_t))(own, name, mem, n);
}

API void oidnSetFilterBool(void *own, const char *name, unsigned char v)
{
    settle();
    struct filter *f = find(own);
    if (f)
    {
        if (!strcmp(name, "hdr"))
            f->hdr = v;
        else if (!strcmp(name, "cleanAux"))
            f->clean = v;
        else if (v)
            f->other = 1;
    }
    OWN(oidnSetFilterBool, void (*)(void *, const char *, unsigned char))(own, name, v);
}

API void oidnSetFilterInt(void *own, const char *name, int v)
{
    settle();
    struct filter *f = find(own);
    if (f)
    {
        if (!strcmp(name, "quality"))
            f->quality = v;
        else if (f->pd && !strcmp(name, "sample_count"))
            f->samples = v;
        else
            f->other = 1;
    }
    OWN(oidnSetFilterInt, void (*)(void *, const char *, int))(own, name, v);
}

API void oidnSetFilterFloat(void *own, const char *name, float v)
{
    settle();
    struct filter *f = find(own);
    if (f)
    {
        if (!strcmp(name, "blend"))
            f->blend = v;
        else
            f->other = 1;
    }
    OWN(oidnSetFilterFloat, void (*)(void *, const char *, float))(own, name, v);
}

API void oidnSetFilterProgressMonitorFunction(void *own, progress_fn fn, void *user)
{
    settle();
    struct filter *f = find(own);
    if (f)
    {
        f->progress = fn;
        f->user = user;
    }
    OWN(oidnSetFilterProgressMonitorFunction, void (*)(void *, progress_fn, void *))(own, fn, user);
}

/* ---- running it */
typedef int (*denoise_fn)(struct ks_denoise *, char *, double *);

struct work
{
    struct ks_denoise d;
    denoise_fn run;
    char text[512];
    double ms;
    int result;
};

static DWORD WINAPI worker(void *p)
{
    struct work *w = p;
    w->result = w->run(&w->d, w->text, &w->ms);
    return 0;
}

static int same(const struct pic *a, const struct pic *b) { return a->format == 3 && a->w == b->w && a->h == b->h; }

static const char *reason(struct filter *f) /* why it is not one for the helper */
{
    char v[8];
    if (f->pd)
    {
        setting("KSGPU_FINAL_OWN", v, sizeof(v));
        if (atoi(v)) return "KSGPU_FINAL_OWN is on";
    }
    if (!f->rt && !f->pd) return "another kind of filter";
    if (f->other) return "a setting that the helper does not know";
    if (f->rt && !f->hdr) return "not HDR";
    if (!f->color.mem || !f->out.mem || f->color.w < 16 || f->color.h < 16 || f->color.w > 16384 || f->color.h > 16384 ||
        !same(&f->color, &f->color) || !same(&f->out, &f->color))
        return "a picture format that the helper does not know";
    if ((f->albedo.mem && !same(&f->albedo, &f->color)) || (f->normal.mem && (!f->albedo.mem || !same(&f->normal, &f->color))))
        return "albedo or normals that the helper does not know";
    if (f->quality && (f->quality < 4 || f->quality > 6)) return "an unknown quality";
    if (!(f->blend >= 0 && f->blend <= 1)) return "an unknown blend";
    return NULL;
}

static int on_gpu(struct filter *f) /* 1 = done or cancelled, 0 = KeyShot's own library has to do it */
{
    static denoise_fn run;
    struct work w = { 0 };
    volatile int32_t state[2] = { 0, 0 };
    HANDLE t;
    int last = -1;
    const char *why = reason(f);
    char v[8];
    setting("KSGPU_DENOISE_CPU", v, sizeof(v));
    if (atoi(v)) why = "switched off";
    if (!why && !run)
    {
        HMODULE m = GetModuleHandleA("cudart64_12.dll");
        if (!m) m = LoadLibraryA("cudart64_12.dll");
        run = m ? (denoise_fn)GetProcAddress(m, "ks_denoise_picture") : NULL;
        if (!run) why = "the helper's library is missing";
    }
    if (why)
    {
        SAY("final denoise %u x %u: %s, so KeyShot's own library does it", (unsigned)f->color.w, (unsigned)f->color.h, why);
        return 0;
    }
#define PIC(p) { (p).mem, (p).row, (p).pixel }
    w.d = (struct ks_denoise){ PIC(f->color), PIC(f->albedo), PIC(f->normal), PIC(f->out), f->color.w, f->color.h,
        f->quality ? f->quality : 6, 1, 1 - f->blend, f->clean,
        state }; /* here blend is how much of the denoised picture to take, for the helper how much of the old one */
    w.run = run;
    w.result = 1;
    OWN(oidnSyncDevice, void (*)(void *))(f->dev); /* copies into its buffers may still be on their way */
    if (f->progress && !f->progress(f->user, 0)) state[1] = 1;
    if (!state[1])
    {
        if (!(t = CreateThread(NULL, 0, worker, &w, 0, NULL))) return 0;
        while (WaitForSingleObject(t, 30) == WAIT_TIMEOUT)
            if (f->progress && !state[1] && state[0] != last)
            {
                last = state[0];
                if (!f->progress(f->user, last / 1000.0)) state[1] = 1;
            }
            else if (f->progress && !state[1] && !f->progress(f->user, last / 1000.0))
                state[1] = 1; /* asked again, so that cancelling is quick */
        CloseHandle(t);
    }
    if (state[1])
    { /* no error: KeyShot's own library reports none here either, and KeyShot knows that it cancelled */
        SAY("final denoise cancelled");
        return 1;
    }
    if (w.result)
    {
        SAY("final denoise: %s, so KeyShot's own library does it", w.text);
        return 0;
    }
    if (f->progress) f->progress(f->user, 1);
    SAY("final denoise %u x %u%s on the GPU in %.0f ms, albedo %d, normal %d, quality %u, blend %.2f", w.d.w, w.d.h,
        f->pd ? " (standard filter for PD)" : "", w.ms, w.d.albedo.mem != NULL, w.d.normal.mem != NULL, w.d.quality, f->blend);
    return 1;
}

static void own_commit(struct filter *f)
{
    if (f && f->commit)
    {
        f->commit = 0;
        OWN(oidnCommitFilter, void (*)(void *))(f->own);
    }
}

static DWORD WINAPI background(void *p)
{
    struct filter *f = p;
    LARGE_INTEGER a, b, q;
    const char *why = NULL;
    int e;
    if (on_gpu(f)) return 0;
    QueryPerformanceCounter(&a);
    own_commit(f);
    OWN(oidnExecuteFilter, void (*)(void *))(f->own);
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&q);
    if ((e = OWN(oidnGetDeviceError, int (*)(void *, const char **))(f->dev, &why)))
        fail(f->dev, e, why); /* its errors belong to the thread that got them */
    SAY("KeyShot's own denoiser: %.0f ms, error %d", (b.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart, e);
    return 0;
}

/* a filter that is not for the helper goes straight on, in the order KeyShot asked for */
/* costs time and memory: only when needed */
API void oidnCommitFilter(void *own)
{
    settle();
    struct filter *f = find(own);
    if (f && !reason(f))
        f->commit = 1;
    else
    {
        if (f) f->commit = 0;
        OWN(oidnCommitFilter, void (*)(void *))(own);
    }
}

static int start(struct filter *f)
{
    AcquireSRWLockExclusive(&jobs);
    settled();
    job = CreateThread(NULL, 0, background, f, CREATE_SUSPENDED, &job_id);
    int ok = job != NULL;
    if (ok) ResumeThread(job);
    ReleaseSRWLockExclusive(&jobs);
    return ok;
}

API void oidnExecuteFilterAsync(void *own)
{
    settle();
    struct filter *f = find(own);
    const char *why = f ? reason(f) : "an unknown filter";
    if (!why && start(f)) return;
    if (why) SAY("final denoise: %s, so KeyShot's own library does it", why);
    own_commit(f);
    OWN(oidnExecuteFilterAsync, void (*)(void *))(own);
}

API void oidnExecuteFilter(void *own)
{
    settle();
    struct filter *f = find(own);
    const char *why = f ? reason(f) : "an unknown filter";
    if (!why && start(f))
    {
        settle();
        return;
    }
    if (why) SAY("final denoise: %s, so KeyShot's own library does it", why);
    own_commit(f);
    OWN(oidnExecuteFilter, void (*)(void *))(own);
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void *x)
{
    if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(self);
    return TRUE;
}
