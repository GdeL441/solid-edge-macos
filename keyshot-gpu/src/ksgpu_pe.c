/* A pretend NVIDIA card for KeyShot 2025.1 on Apple GPUs, Windows side: the CUDA, cuRAND and OptiX 8.0 functions that its
 * luxoptix.so and luxgpupt.so import. Work is done by libksgpu.dylib (ksgpu_mac.m).
 * Built as cudart64_12.dll; curand64_10.dll, nvcuda.dll and nvoptix.dll only forward to it (build.sh).
 * Declarations follow the public CUDA 12.3 and OptiX 8.0 interfaces. Settings: environment or HKCU\Software\KeyShotGpu,
 * KSGPU_DIR = macOS folder with libksgpu.dylib and the translated programs, KSGPU_LOG = 1 every call, 2 also copies. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "ksgpu.h"

#define API __declspec(dllexport)
#define UNIX __attribute__((sysv_abi))
typedef int err;

enum
{
    OK = 0,
    EINVAL_ = 1,
    ENOMEM_ = 2,
    ENODEV_ = 100,
    EHANDLE = 400,
    ENOSUP = 801,
    OX_INVALID = 7001,
    OX_MEM = 7002,
    OX_COMPILE = 7200,
    OX_LINK = 7251,
    OX_NOSUP = 7800,
    OX_ABI = 7801,
    OX_SIZE = 7802,
    OX_UNKNOWN = 7999
};

static int logging;
static char gpu_name[256];
static uint64_t gpu_memory;
#define SAY(...)                                \
    do                                          \
    {                                           \
        fprintf(stderr, "ksgpu: " __VA_ARGS__); \
        fputc('\n', stderr);                    \
    } while (0)
#define LOG(...)                       \
    do                                 \
    {                                  \
        if (logging) SAY(__VA_ARGS__); \
    } while (0)
#define BAD(code, ...)             \
    ({                             \
        SAY("ERROR " __VA_ARGS__); \
        (code);                    \
    }) /* every error that KeyShot gets to see is in the log, always */

/* ---- the recorder (KSGPU_TIMES = 1): every call from KeyShot with its time, so that what lies between two calls is KeyShot's
 * own work. Kept in memory, written to out/times-<process>.txt ten times a second by a thread of its own. Calls under 0.1 ms
 * without much data are only counted. Off: one comparison per call. */
static int timing = -1;
static double tick(void);

struct event
{
    const char *name;
    double from, to;
    uint64_t bytes, a, b;
    DWORD thread;
    LONG small, small_us;
    volatile LONG full;
};

enum
{
    EVENTS = 1 << 14,
    EVENTS_MOST = 400000
};
static struct event *events;
static volatile LONG ev_next, ev_small, ev_small_us, ev_lost;
static LONG ev_read;
static __thread int ev_depth;

static DWORD WINAPI ev_writer(void *f)
{
    static char big[1 << 16];
    setvbuf(f, big, _IOFBF, sizeof(big));
    fprintf(f, "# start ms, end ms, thread, call, bytes (launch: pixels), a, b (copy: to, from; launch: GPU us, us before the "
               "last part was sent + parts << 32), short calls since the last line: number, us\n");
    for (;;)
    {
        Sleep(100);
        for (; ev_read < EVENTS_MOST; ev_read++)
        {
            struct event *e = events + (ev_read & (EVENTS - 1));
            if (!e->full) break;
            fprintf(f, "%.3f %.3f %lu %s %llu %llx %llx %ld %ld\n", e->from, e->to, e->thread, e->name,
                (unsigned long long)e->bytes, (unsigned long long)e->a, (unsigned long long)e->b, e->small, e->small_us);
            MemoryBarrier();
            e->full = 0;
        }
        if (ev_lost) fprintf(f, "# %ld calls lost\n", InterlockedExchange(&ev_lost, 0));
        fflush(f);
        if (ev_read >= EVENTS_MOST)
        {
            timing = 0;
            fprintf(f, "# full\n");
            fclose(f);
            return 0;
        }
    }
}

static void setting(const char *name, char *out, DWORD size);

static BOOL CALLBACK ev_begin(INIT_ONCE *o, void *p, void **x)
{
    char v[8], dir[900], name[1000];
    FILE *f = NULL;
    setting("KSGPU_TIMES", v, sizeof(v));
    setting("KSGPU_DIR", dir, sizeof(dir));
    if (atoi(v) && *dir)
    {
        snprintf(name, sizeof(name), "Z:%s/times-%lu.txt", dir, GetCurrentProcessId());
        f = fopen(name, "w");
    }
    if (f && (events = calloc(EVENTS, sizeof(*events))))
    {
        CloseHandle(CreateThread(NULL, 0, ev_writer, f, 0, NULL));
        timing = 1;
    }
    else
        timing = 0;
    return TRUE;
}

struct timed
{
    const char *name;
    double from;
    uint64_t bytes, a, b;
};

static struct timed ev_start(const char *name, uint64_t bytes, uint64_t a, uint64_t b)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    struct timed t = { name, 0, bytes, a, b };
    if (timing < 0) InitOnceExecuteOnce(&once, ev_begin, NULL, NULL);
    if (timing > 0 && !ev_depth++) t.from = tick();
    return t;
}

static void ev_end(struct timed *t)
{
    double now;
    LONG i;
    struct event *e;
    if (timing <= 0) return;
    if (ev_depth > 0) ev_depth--;
    if (!t->from) return;
    now = tick();
    if (now - t->from < 0.1 && t->bytes < 1 << 20)
    {
        InterlockedIncrement(&ev_small);
        InterlockedExchangeAdd(&ev_small_us, (LONG)((now - t->from) * 1000 + 0.5));
        return;
    }
    do
    {
        i = ev_next;
        if (events[i & (EVENTS - 1)].full)
        {
            InterlockedIncrement(&ev_lost);
            return;
        }
    } while (InterlockedCompareExchange(&ev_next, i + 1, i) != i);
    e = events + (i & (EVENTS - 1));
    e->name = t->name;
    e->from = t->from;
    e->to = now;
    e->bytes = t->bytes;
    e->a = t->a;
    e->b = t->b;
    e->thread = GetCurrentThreadId();
    e->small = InterlockedExchange(&ev_small, 0);
    e->small_us = InterlockedExchange(&ev_small_us, 0);
    MemoryBarrier();
    e->full = 1;
}

#define TIME(bytes, a, b) \
    struct timed _t __attribute__((cleanup(ev_end))) = ev_start(__func__, bytes, (uint64_t)(a), (uint64_t)(b))

/* ---- the way to macOS: Wine's own switch to the unix stack, with functions found through winemac.so's dlsym (as in
 * opengl-wrapper/ui_pad.h) */
typedef LONG(WINAPI *switch_fn)(UINT64, unsigned int, void *);
static switch_fn *dispatcher;

struct load
{
    void *(UNIX *dlsym)(void *, const char *);
    char lib[1024], error[512];
    void *entry;
};

static UNIX LONG unix_load(void *arg)
{
    struct load *l = arg;
    void *(UNIX * open)(const char *, int) = (void *)l->dlsym((void *)-2, "dlopen");
    const char *(UNIX * why)(void) = (void *)l->dlsym((void *)-2, "dlerror");
    void *h;
    int i;
    if (!open || !why) return 1;
    if ((h = open(l->lib, 2))) l->entry = l->dlsym(h, "ks_entry");
    if (!l->entry)
    {
        const char *e = why();
        for (i = 0; e && e[i] && i < 511; i++) l->error[i] = e[i];
        return 1;
    }
    return 0;
}

static void *table[2] = { (void *)unix_load, NULL };

static int import_of(BYTE *base, const char *name, void **out)
{
    /* the pointer that dyld put into a Mach-O image for an imported function: the indirect symbols of its pointer sections */
    uint32_t n = *(uint32_t *)(base + 16), i, j, k;
    BYTE *c = base + 32;
    uint64_t slide = 0, text = 0, link = 0, linkoff = 0;
    uint32_t symoff = 0, stroff = 0, indoff = 0;
    for (i = 0; i < n; i++, c += *(uint32_t *)(c + 4))
    {
        if (*(uint32_t *)c == 0x19 && !strcmp((char *)c + 8, "__TEXT")) text = *(uint64_t *)(c + 24);
        if (*(uint32_t *)c == 0x19 && !strcmp((char *)c + 8, "__LINKEDIT"))
        {
            link = *(uint64_t *)(c + 24);
            linkoff = *(uint64_t *)(c + 40);
        }
        if (*(uint32_t *)c == 2)
        {
            symoff = *(uint32_t *)(c + 8);
            stroff = *(uint32_t *)(c + 16);
        }
        if (*(uint32_t *)c == 0xb) indoff = *(uint32_t *)(c + 56);
    }
    if (!link || !symoff || !indoff) return 0;
    slide = (uint64_t)base - text;
    BYTE *le = (BYTE *)(link + slide - linkoff);
    uint32_t *ind = (uint32_t *)(le + indoff);
    for (i = 0, c = base + 32; i < n; i++, c += *(uint32_t *)(c + 4))
    {
        if (*(uint32_t *)c != 0x19) continue;
        for (j = 0; j < *(uint32_t *)(c + 64); j++)
        {
            BYTE *s = c + 72 + 80 * j;
            uint32_t type = *(uint32_t *)(s + 64) & 0xff, first = *(uint32_t *)(s + 68);
            uint64_t *at = (uint64_t *)(*(uint64_t *)(s + 32) + slide);
            if (type != 6 && type != 7) continue;
            for (k = 0; k < *(uint64_t *)(s + 40) / 8; k++)
            {
                uint32_t id = ind[first + k];
                if (id & 0xc0000000) continue;
                if (!strcmp((char *)le + stroff + *(uint32_t *)(le + symoff + 16 * (uint64_t)id), name))
                {
                    *out = (void *)at[k];
                    return *out != NULL;
                }
            }
        }
    }
    return 0;
}

static void setting(const char *name, char *out, DWORD size)
{
    DWORD n = size;
    *out = 0;
    if (GetEnvironmentVariableA(name, out, size)) return;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\KeyShotGpu", name, RRF_RT_REG_SZ, NULL, out, &n)) *out = 0;
}

static int mac(struct ks_req *q)
{
    LONG status;
    q->ok = 0;
    status = (*dispatcher)((UINT64)(ULONG_PTR)table, 1, q);
    if (status)
        SAY("ERROR request %u %s, status %08lx, arguments %llx %llx %llx %llx", (unsigned)q->op,
            status < 0 ? "crashed on the macOS side" : "was refused", status, (unsigned long long)q->a[0],
            (unsigned long long)q->a[1], (unsigned long long)q->a[2], (unsigned long long)q->a[3]);
    return status || !q->ok;
}

static int together; /* KSGPU_TOGETHER = 1: a launch returns only at its end, as before */
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static int alive;

static BOOL CALLBACK begin(INIT_ONCE *o, void *p, void **x)
{
    typedef LONG(WINAPI * query_fn)(HANDLE, const void *, int, void *, SIZE_T, SIZE_T *);
    static const WCHAR *const users[] = { L"winemac.drv", L"winemetalgl.dll", L"winemetal.dll" };
    query_fn query = (query_fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryVirtualMemory");
    static struct load l;
    char dir[900], v[8];
    struct ks_req q = { KS_INIT };
    int i, j;

    setting("KSGPU_LOG", v, sizeof(v));
    logging = atoi(v);
    setting("KSGPU_DIR", dir, sizeof(dir));
    if (!*dir) return TRUE;
    dispatcher = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_unix_call_dispatcher");
    if (!dispatcher || !*dispatcher || !query)
    {
        SAY("not under the expected Wine");
        return TRUE;
    }
    LoadLibraryW(L"user32.dll");
    GetDesktopWindow();
    for (i = 0; i < 3 && !l.dlsym; i++)
    {
        HMODULE m = GetModuleHandleW(users[i]);
        void *funcs = NULL;
        BYTE *base;
        if (!m && !(m = LoadLibraryW(users[i]))) continue;
        if (query(GetCurrentProcess(), m, 1000, &funcs, sizeof(funcs), NULL) || !funcs) continue; /* MemoryWineUnixFuncs */
        base = (BYTE *)((ULONG_PTR)funcs & ~(ULONG_PTR)0xfff);
        for (j = 0; j < 4096 && *(uint32_t *)base != 0xfeedfacf; j++) base -= 0x1000;
        if (*(uint32_t *)base == 0xfeedfacf) import_of(base, "_dlsym", (void **)&l.dlsym);
    }
    if (!l.dlsym)
    {
        SAY("no way to macOS found");
        return TRUE;
    }
    snprintf(l.lib, sizeof(l.lib), "%s/libksgpu.dylib", dir);
    if ((*dispatcher)((UINT64)(ULONG_PTR)table, 0, &l) || !l.entry)
    {
        SAY("%s", l.error);
        return TRUE;
    }
    table[1] = l.entry;
    strcat(dir, "/programs");
    q.p[0] = dir;
    q.p[1] = gpu_name;
    q.a[0] = logging;
    setting("KSGPU_CAPTURE", v, sizeof(v));
    q.a[1] = atoi(v);
    setting("KSGPU_TOGETHER", v, sizeof(v));
    together = atoi(v);
    if (mac(&q)) return TRUE;
    gpu_memory = q.r[0];
    alive = 1;
    LOG("%s, %llu MB for the GPU", gpu_name, (unsigned long long)gpu_memory >> 20);
    return TRUE;
}

static int ready(void)
{
    InitOnceExecuteOnce(&once, begin, NULL, NULL);
    return alive;
}

/* NVIDIA's driver library, as far as KeyShot 2025.1 asks it: "is there an NVIDIA driver and which version". luxgpupt.so wants
 * NvAPI_Initialize to succeed and a driver of at least 545.84. The runtime always puts a nvapi64.dll of its own in place, by name
 * (GRAPHICS_BACKEND=dxmt), whatever file is asked for, and that one says "no NVIDIA device". So its only entry point is led here,
 * in the memory of this process; the file, which other programs share, stays as it is. Everything else is "not available". */
static int nv_ok(void) { return 0; }

static int nv_version(unsigned *v, char *branch)
{
    LOG("driver version asked");
    if (!v || !branch) return -5;
    *v = 55186;
    strcpy(branch, "r550_00");
    return 0;
}

static void *nv_query(unsigned id)
{
    switch (id)
    {
    case 0x0150E828: /* Initialize */
    case 0xD22BDD7E: /* Unload */
        return (void *)nv_ok;
    case 0x2926AAAD: /* SYS_GetDriverAndBranchVersion */
        return (void *)nv_version;
    }
    return NULL;
}

static void nv_redirect(void)
{
    HMODULE m = LoadLibraryA("nvapi64.dll");
    BYTE *f = m ? (BYTE *)GetProcAddress(m, "nvapi_QueryInterface") : NULL;
    DWORD old;
    void *to = (void *)nv_query;
    if (!f || !VirtualProtect(f, 12, PAGE_EXECUTE_READWRITE, &old))
    {
        SAY("no nvapi64.dll to redirect");
        return;
    }
    f[0] = 0x48;
    f[1] = 0xB8;
    memcpy(f + 2, &to, 8);
    f[10] = 0xFF;
    f[11] = 0xE0; /* mov rax, nv_query; jmp rax */
    VirtualProtect(f, 12, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 12);
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void *x)
{
    if (why == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(self);
        nv_redirect();
    }
    return TRUE;
}

/* ---- the launch that runs in the background. KeyShot works on the previous picture meanwhile, as with a card of its own. Every
 * call that needs the result, or could change what the launch reads, waits for its end first (WAIT); an error of the launch comes
 * out of the first of them that can give one. */
static SRWLOCK launching = SRWLOCK_INIT;
static volatile LONG started, ended;
static double began, last_gpu, ends[64];
static int late;
static char late_why[512], about[160];
static void measure(double gpu, double all);

static void finished(double gpu, int bad) /* with the lock held */
{
    last_gpu = gpu;
    ends[started & 63] = began + gpu;
    if (bad) late = 1;
    measure(gpu, gpu);
    LOG("%s: %s %.1f ms", about, bad ? late_why : "ok", gpu);
    InterlockedExchange(&ended, started);
}

static void settle_locked(void)
{
    if (started == ended) return;
    struct ks_req q = { KS_WAIT, .p = { NULL, late_why } };
    int bad = mac(&q);
    finished(q.r[0] / 1000.0, bad);
}

static int settle(void)
{
    int bad;
    if (started == ended && !late) return OK;
    AcquireSRWLockExclusive(&launching);
    settle_locked();
    bad = late;
    ReleaseSRWLockExclusive(&launching);
    return bad ? 999 : OK;
}

static int settled(void)
{
    int bad = settle();
    if (bad)
    {
        late = 0;
        return BAD(bad, "the launch before this call failed: %s", late_why);
    }
    return OK;
}

#define WAIT() settle()

/* ---- memory */
static SRWLOCK guard = SRWLOCK_INIT;

static struct block
{
    uint64_t gpu, size;
    char *cpu;
} *blocks;

static int nblocks, room;

static void *host(const void *p)
{
    int lo = 0, hi;
    uint64_t a = (uint64_t)p;
    void *r = (void *)p;
    AcquireSRWLockShared(&guard);
    hi = nblocks;
    while (lo < hi)
    {
        int m = (lo + hi) / 2;
        if (blocks[m].gpu <= a)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo && a - blocks[lo - 1].gpu < blocks[lo - 1].size) r = blocks[lo - 1].cpu + (a - blocks[lo - 1].gpu);
    ReleaseSRWLockShared(&guard);
    return r;
}

API err cudaMalloc(void **out, size_t size)
{
    TIME(size, 0, 0);
    struct ks_req q = { KS_ALLOC, .a = { size } };
    int i;
    if (!ready()) return BAD(ENODEV_, "%s: no device", __func__);
    *out = NULL;
    if (!size) return OK;
    if (mac(&q)) return BAD(ENOMEM_, "cudaMalloc(%llu)", (unsigned long long)size);
    AcquireSRWLockExclusive(&guard);
    if (nblocks == room) blocks = realloc(blocks, (room = room ? 2 * room : 256) * sizeof(*blocks));
    for (i = nblocks++; i && blocks[i - 1].gpu > q.r[0]; i--) blocks[i] = blocks[i - 1];
    blocks[i] = (struct block){ q.r[0], size, (char *)q.r[1] };
    ReleaseSRWLockExclusive(&guard);
    *out = (void *)q.r[0];
    if (logging > 1) LOG("malloc %llu -> %p", (unsigned long long)size, *out);
    return OK;
}

API err cudaFree(void *p)
{
    TIME(0, p, 0);
    WAIT();
    struct ks_req q = { KS_FREE, .a = { (uint64_t)p } };
    int i;
    if (!p) return OK;
    AcquireSRWLockExclusive(&guard);
    for (i = 0; i < nblocks && blocks[i].gpu != q.a[0]; i++);
    if (i < nblocks)
    {
        memmove(blocks + i, blocks + i + 1, (nblocks - i - 1) * sizeof(*blocks));
        nblocks--;
    }
    else
        i = -1;
    ReleaseSRWLockExclusive(&guard);
    return i < 0 || mac(&q) ? BAD(EINVAL_, "cudaFree(%p)%s", p, i < 0 ? ": not from cudaMalloc" : "") : OK;
}

API err cudaMallocAsync(void **o, size_t n, void *s)
{
    TIME(0, 0, 0);
    return cudaMalloc(o, n);
}

API err cudaMallocAsync_ptsz(void **o, size_t n, void *s)
{
    TIME(0, 0, 0);
    return cudaMalloc(o, n);
}

API err cudaFreeAsync(void *p, void *s)
{
    TIME(0, 0, 0);
    WAIT();
    return cudaFree(p);
}

API err cudaFreeAsync_ptsz(void *p, void *s)
{
    TIME(0, 0, 0);
    WAIT();
    return cudaFree(p);
}

static double tick(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}

static double sum_gpu, sum_launch, sum_picture, sum_copy, sum_bytes, since;
static int counted;

API err cudaMemcpy(void *d, const void *s, size_t n, int kind)
{
    TIME(n, d, s);
    if (settled()) return 999;
    double t;
    if (logging > 1) LOG("copy %llu kind %d", (unsigned long long)n, kind);
    if (!n) return OK;
    t = tick();
    if (n < 1 << 20)
        memmove(host(d), host(s), n);
    else
    {
        struct ks_req q = { KS_COPY, .a = { (uint64_t)host(d), (uint64_t)host(s), n } };
        if (mac(&q)) return BAD(EINVAL_, "cudaMemcpy(%p, %p, %llu)", d, s, (unsigned long long)n);
    }
    sum_copy += tick() - t;
    sum_bytes += n;
    return OK;
}

API err cudaMemcpyAsync(void *d, const void *s, size_t n, int k, void *st)
{
    TIME(n, d, s);
    WAIT();
    return cudaMemcpy(d, s, n, k);
}

API err cudaMemcpyAsync_ptsz(void *d, const void *s, size_t n, int k, void *st)
{
    TIME(n, d, s);
    WAIT();
    return cudaMemcpy(d, s, n, k);
}

API err cudaMemsetAsync(void *d, int v, size_t n, void *st)
{
    TIME(n, d, 0);
    WAIT();
    if (n) memset(host(d), v, n);
    return OK;
}

API err cudaMemGetInfo(size_t *fr, size_t *total)
{
    TIME(0, 0, 0);
    struct ks_req q = { KS_USED };
    if (!ready() || mac(&q)) return BAD(ENODEV_, "cudaMemGetInfo");
    *total = gpu_memory;
    *fr = gpu_memory > q.r[0] ? gpu_memory - q.r[0] : 0;
    return OK;
}

/* ---- arrays and textures */
struct desc
{
    int x, y, z, w, f;
};

struct extent
{
    size_t w, h, d;
};

struct array
{
    uint64_t tex;
    struct extent e;
    struct desc c;
    uint32_t fmt, bytes, level, levels;
    struct array *parent;
    char *mem;
    unsigned gl;
    int gl_format;
};

static uint32_t fmt_of(const struct desc *c, int element)
{
    int n = (c->x != 0) + (c->y != 0) + (c->z != 0) + (c->w != 0);
    int i = n == 1 ? 0 : n == 2 ? 1 : n == 4 ? 2 : -1;
    static const uint8_t F[3][3] = { { 0, 0, 0 }, { KS_R16F, KS_RG16F, KS_RGBA16F }, { KS_R32F, KS_RG32F, KS_RGBA32F } },
                         U[3][3] = { { KS_R8, KS_RG8, KS_RGBA8 }, { KS_R16, KS_RG16, KS_RGBA16 },
                             { KS_R32I, KS_RG32I, KS_RGBA32I } };
    int b = c->x == 8 ? 0 : c->x == 16 ? 1 : c->x == 32 ? 2 : -1;
    if (i < 0 || b < 0) return 0;
    if (c->f == 2) return F[b][i];
    if (element && b < 2) SAY("whole numbers of %d bits in a texture are read as fractions", c->x);
    return c->f < 2 ? U[b][i] : 0;
}

static err new_array(struct array **out, const struct desc *c, size_t w, size_t h, size_t d, int levels, unsigned flags)
{
    struct array *a = calloc(levels > 1 ? levels : 1, sizeof(*a));
    struct ks_req q = { KS_TEX_NEW };
    int i;
    if (!ready()) return BAD(ENODEV_, "%s: no device", __func__);
    a->c = *c;
    a->fmt = fmt_of(c, 0);
    a->bytes = (c->x + c->y + c->z + c->w) / 8;
    a->levels = levels;
    q.a[0] = w;
    q.a[1] = h;
    q.a[2] = d;
    q.a[3] = levels;
    q.a[4] = a->fmt;
    LOG("array %llu x %llu x %llu, %d levels, %d %d %d %d kind %d flags %u", (unsigned long long)w, (unsigned long long)h,
        (unsigned long long)d, levels, c->x, c->y, c->z, c->w, c->f, flags);
    if (!a->fmt || (flags & 5) || mac(&q))
    {
        free(a);
        return BAD(ENOSUP, "array %llu x %llu x %llu, %d levels, %d %d %d %d kind %d flags %u", (unsigned long long)w,
            (unsigned long long)h, (unsigned long long)d, levels, c->x, c->y, c->z, c->w, c->f, flags);
    }
    a->tex = q.r[0];
    for (i = 0; i < levels || !i; i++)
    {
        a[i] = a[0];
        a[i].level = i;
        a[i].e = (struct extent){ max(w >> i, 1), h ? max(h >> i, 1) : 0, d ? max(d >> i, 1) : 0 };
        if (i) a[i].parent = a;
    }
    *out = a;
    return OK;
}

static err free_array(struct array *a)
{
    struct ks_req q = { KS_TEX_FREE };
    if (!a || a->parent || a->mem) return OK;
    q.a[0] = a->tex;
    mac(&q);
    free(a);
    return OK;
}

API err cudaMallocArray(struct array **o, const struct desc *c, size_t w, size_t h, unsigned f)
{
    TIME(0, 0, 0);
    WAIT();
    return new_array(o, c, w, h, 0, 1, f);
}

API err cudaMalloc3DArray(struct array **o, const struct desc *c, struct extent e, unsigned f)
{
    TIME(0, 0, 0);
    WAIT();
    return new_array(o, c, e.w, e.h, e.d, 1, f);
}

API err cudaMallocMipmappedArray(struct array **o, const struct desc *c, struct extent e, unsigned n, unsigned f)
{
    TIME(0, 0, 0);
    WAIT();
    return new_array(o, c, e.w, e.h, e.d, n, f);
}

API err cudaFreeArray(struct array *a)
{
    TIME(0, 0, 0);
    WAIT();
    return free_array(a);
}

API err cudaFreeMipmappedArray(struct array *a)
{
    TIME(0, 0, 0);
    WAIT();
    return free_array(a);
}

API err cudaGetMipmappedArrayLevel(struct array **o, struct array *a, unsigned n)
{
    TIME(0, 0, 0);
    if (n >= a->levels) return BAD(EINVAL_, "cudaGetMipmappedArrayLevel(level %u of %u)", n, a->levels);
    *o = a + n;
    return OK;
}

API err cudaArrayGetInfo(struct desc *c, struct extent *e, unsigned *f, struct array *a)
{
    TIME(0, 0, 0);
    if (c) *c = a->c;
    if (e) *e = a->e;
    if (f) *f = 0;
    return OK;
}

API struct desc cudaCreateChannelDesc(int x, int y, int z, int w, int f)
{
    TIME(0, 0, 0);
    return (struct desc){ x, y, z, w, f };
}

static err copy_array(
    struct array *a, int to, void *mem, size_t pitch, size_t slice, size_t x, size_t y, size_t z, size_t w, size_t h, size_t d)
{
    struct ks_copy c = { a->tex, host(mem), pitch, slice, a->level, to, (uint32_t)x, (uint32_t)y, (uint32_t)z, (uint32_t)w,
        (uint32_t)h, (uint32_t)d };
    struct ks_req q = { KS_TEX_COPY, .p = { &c } };
    size_t i;
    if (logging > 1)
        LOG("array copy to %d, %llu x %llu x %llu level %u", to, (unsigned long long)w, (unsigned long long)h,
            (unsigned long long)d, a->level);
    if (!a->mem)
        return mac(&q)
                   ? BAD(EINVAL_, "array copy to %d: level %u of %u, at %llu %llu %llu size %llu %llu %llu, memory %p pitch %llu",
                         to, a->level, a->levels, (unsigned long long)x, (unsigned long long)y, (unsigned long long)z,
                         (unsigned long long)w, (unsigned long long)h, (unsigned long long)d, mem, (unsigned long long)pitch)
                   : OK;
    for (i = 0; i < max(h, 1); i++)
    {
        char *p = a->mem + ((y + i) * a->e.w + x) * a->bytes, *o = (char *)c.mem + i * pitch;
        if (to)
            memcpy(p, o, w * a->bytes);
        else
            memcpy(o, p, w * a->bytes);
    }
    return OK;
}

/* a copy without a width or height does nothing: the smallest level of KeyShot's environment picture is 1 x 0, without data */
API err cudaMemcpy2DToArray(struct array *a, size_t x, size_t y, const void *s, size_t pitch, size_t w, size_t h, int k)
{
    TIME(w * h, a, s);
    WAIT();
    return !w || !h ? OK : copy_array(a, 1, (void *)s, pitch, pitch * h, x / a->bytes, y, 0, w / a->bytes, h, 1);
}

static err linear(struct array *a, int to, char *m, size_t x, size_t y, size_t n)
{
    size_t row = a->e.w * a->bytes;
    err e; /* "count" bytes that may run over several rows */
    while (n)
    {
        size_t w = x || n < row ? min(n, row - x) : row, h = x || n < row ? 1 : n / row;
        if ((e = copy_array(a, to, m, w, w * h, x / a->bytes, y, 0, w / a->bytes, h, 1))) return e;
        m += w * h;
        n -= w * h;
        y += h;
        x = 0;
    }
    return OK;
}

API err cudaMemcpyToArray(struct array *a, size_t x, size_t y, const void *s, size_t n, int k)
{
    TIME(n, a, s);
    WAIT();
    return linear(a, 1, (char *)s, x, y, n);
}

API err cudaMemcpyFromArray(void *d, struct array *a, size_t x, size_t y, size_t n, int k)
{
    TIME(n, d, a);
    WAIT();
    return linear(a, 0, d, x, y, n);
}

struct pitched
{
    char *p;
    size_t pitch, xsize, ysize;
};

struct copy3d
{
    struct array *sa;
    size_t sx, sy, sz;
    struct pitched sp;
    struct array *da;
    size_t dx, dy, dz;
    struct pitched dp;
    struct extent e;
    int kind;
};

API err cudaMemcpy3D(const struct copy3d *c)
{
    TIME(c->e.w * c->e.h * c->e.d, 0, 0);
    WAIT();
    size_t z, y;
    if (!c->e.w || !c->e.h || !c->e.d) return OK;
    if (c->da && !c->sa)
        return copy_array(c->da, 1, c->sp.p + c->sz * c->sp.pitch * c->sp.ysize + c->sy * c->sp.pitch + c->sx, c->sp.pitch,
            c->sp.pitch * c->sp.ysize, c->dx, c->dy, c->dz, c->e.w, c->e.h, c->e.d);
    if (c->sa && !c->da)
        return copy_array(c->sa, 0, c->dp.p + c->dz * c->dp.pitch * c->dp.ysize + c->dy * c->dp.pitch + c->dx, c->dp.pitch,
            c->dp.pitch * c->dp.ysize, c->sx, c->sy, c->sz, c->e.w, c->e.h, c->e.d);
    if (c->sa) return BAD(ENOSUP, "cudaMemcpy3D between arrays is not done");
    for (z = 0; z < c->e.d; z++)
        for (y = 0; y < c->e.h; y++)
            memcpy((char *)host(c->dp.p) + ((c->dz + z) * c->dp.ysize + c->dy + y) * c->dp.pitch + c->dx,
                (char *)host(c->sp.p) + ((c->sz + z) * c->sp.ysize + c->sy + y) * c->sp.pitch + c->sx, c->e.w);
    return OK;
}

struct resource
{
    int type;

    union
    {
        struct array *a;

        struct
        {
            void *p;
            struct desc c;
            size_t bytes;
        } line;

        struct
        {
            void *p;
            struct desc c;
            size_t w, h, pitch;
        } flat;

        int pad[32];
    } u;
};

struct texdesc
{
    int address[3], filter, read, srgb;
    float border[4];
    int normalized;
    unsigned aniso;
    int mip;
    float bias, lo, hi;
    int trilinear, seamless;
};

API err cudaCreateTextureObject(uint64_t *out, const struct resource *r, const struct texdesc *t, const void *view)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_TEX_REF };
    float lod[2] = { t->lo, t->hi };
    const struct desc *c;
    q.a[1] = (t->address[0] & 3) | (t->address[1] & 3) << 4 | (t->address[2] & 3) << 8;
    q.a[2] = (t->filter ? KS_TEX_LINEAR : 0) | (t->normalized ? 0 : KS_TEX_TEXELS) | (t->mip ? KS_TEX_MIP_LINEAR : 0) |
             (t->srgb ? KS_TEX_SRGB : 0);
    q.p[0] = lod;
    if (r->type < 2)
    {
        c = &r->u.a->c;
        q.a[0] = r->u.a->tex;
        if (r->type == 0) lod[0] = lod[1] = (float)r->u.a->level;
    }
    else if (r->type == 2)
    {
        c = &r->u.line.c;
        q.a[4] = (uint64_t)r->u.line.p;
        q.a[5] = r->u.line.bytes * 8 / max(c->x + c->y + c->z + c->w, 1);
        q.a[7] = r->u.line.bytes;
    }
    else
    {
        c = &r->u.flat.c;
        q.a[4] = (uint64_t)r->u.flat.p;
        q.a[5] = r->u.flat.w;
        q.a[6] = r->u.flat.h;
        q.a[7] = r->u.flat.pitch;
    }
    q.a[3] = fmt_of(c, t->read == 0 && c->f < 2);
    LOG("texture object: resource %d, bits %d kind %d, address %d %d %d, filter %d, read %d, srgb %d, normalized %d, view %d",
        r->type, c->x, c->f, t->address[0], t->address[1], t->address[2], t->filter, t->read, t->srgb, t->normalized,
        view != NULL);
    if (t->srgb) SAY("sRGB textures are not converted yet");
    if (mac(&q)) return BAD(ENOSUP, "cudaCreateTextureObject: resource %d, bits %d kind %d", r->type, c->x, c->f);
    *out = q.r[0];
    return OK;
}

API err cudaDestroyTextureObject(uint64_t t)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_TEX_UNREF, .a = { t } };
    return !t || !mac(&q) ? OK : BAD(EINVAL_, "cudaDestroyTextureObject(%llx)", (unsigned long long)t);
}

/* ---- OpenGL picture of the window: kept in main memory, handed to OpenGL when KeyShot is done with it */
struct gl
{
    void(WINAPI *bind)(unsigned, unsigned), (WINAPI * level)(unsigned, int, unsigned, int *), (WINAPI * get)(unsigned, int *),
        (WINAPI * store)(unsigned, int), (WINAPI * sub)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
};

static struct gl *gl(void)
{
    static struct gl g;
    HMODULE m = GetModuleHandleW(L"opengl32.dll");
    if (!g.bind && m)
    {
        g.level = (void *)GetProcAddress(m, "glGetTexLevelParameteriv");
        g.get = (void *)GetProcAddress(m, "glGetIntegerv");
        g.store = (void *)GetProcAddress(m, "glPixelStorei");
        g.sub = (void *)GetProcAddress(m, "glTexSubImage2D");
        g.bind = (void *)GetProcAddress(m, "glBindTexture");
    }
    return g.bind ? &g : NULL;
}

API err cudaGraphicsGLRegisterImage(struct array **out, unsigned tex, unsigned target, unsigned flags)
{
    TIME(0, 0, 0);
    WAIT();
    struct gl *g = gl();
    struct array *a;
    int was = 0, w = 0, h = 0, f = 0;
    if (!g || target != 0xde1)
        return BAD(ENOSUP, "cudaGraphicsGLRegisterImage(texture %u, target %x)%s", tex, target, g ? "" : ": no OpenGL");
    g->get(0x8069, &was);
    g->bind(target, tex);
    g->level(target, 0, 0x1000, &w);
    g->level(target, 0, 0x1001, &h);
    g->level(target, 0, 0x1003, &f);
    g->bind(target, was);
    LOG("OpenGL texture %u: %d x %d format %x", tex, w, h, f);
    if (w <= 0 || h <= 0 || (f != 0x8814 && f != 0x881a && f != 0x8058))
        return BAD(ENOSUP, "OpenGL texture %u, %d x %d, of format %x cannot be shared", tex, w, h, f);
    a = calloc(1, sizeof(*a));
    a->gl = tex;
    a->gl_format = f;
    a->e = (struct extent){ w, h, 0 };
    a->levels = 1;
    a->bytes = f == 0x8814 ? 16 : f == 0x881a ? 8 : 4;
    a->c.x = a->c.y = a->c.z = a->c.w = a->bytes * 2;
    a->c.f = f == 0x8058 ? 1 : 2;
    a->mem = calloc((size_t)w * h, a->bytes);
    *out = a;
    return OK;
}

API err cudaGraphicsUnregisterResource(struct array *a)
{
    TIME(0, 0, 0);
    WAIT();
    if (a)
    {
        free(a->mem);
        free(a);
    }
    return OK;
}

API err cudaGraphicsMapResources(int n, struct array **a, void *s)
{
    TIME(0, 0, 0);
    return OK;
}

API err cudaGraphicsSubResourceGetMappedArray(struct array **o, struct array *a, unsigned i, unsigned l)
{
    TIME(0, 0, 0);
    *o = a;
    return OK;
}

API err cudaGraphicsUnmapResources(int n, struct array **a, void *s)
{
    TIME(0, 0, 0);
    WAIT();
    double t = tick();
    struct gl *g = gl();
    int i, was = 0, align = 4, row = 0;
    for (i = 0; g && i < n; i++)
    {
        struct ks_req p = { KS_PICTURE, .a = { a[i]->e.w, a[i]->e.h, a[i]->bytes }, .p = { a[i]->mem } };
        mac(&p);
        g->get(0x8069, &was);
        g->get(0xcf5, &align);
        g->get(0xcf2, &row);
        g->store(0xcf5, 1);
        g->store(0xcf2, 0);
        g->bind(0xde1, a[i]->gl);
        g->sub(0xde1, 0, 0, 0, (int)a[i]->e.w, (int)a[i]->e.h, 0x1908,
            a[i]->gl_format == 0x8814   ? 0x1406
            : a[i]->gl_format == 0x881a ? 0x140b
                                        : 0x1401,
            a[i]->mem);
        g->bind(0xde1, was);
        g->store(0xcf5, align);
        g->store(0xcf2, row);
    }
    sum_picture += tick() - t;
    return OK;
}

/* ---- the device */
API err cudaGetDeviceCount(int *n)
{
    TIME(0, 0, 0);
    *n = ready();
    LOG("devices: %d", *n);
    return *n ? OK : BAD(ENODEV_, "cudaGetDeviceCount: no device");
}

API err cudaGetDevice(int *d)
{
    TIME(0, 0, 0);
    *d = 0;
    return ready() ? OK : BAD(ENODEV_, "cudaGetDevice: no device");
}

API err cudaSetDevice(int d)
{
    TIME(0, 0, 0);
    return ready() && d == 0 ? OK : BAD(101, "cudaSetDevice(%d)", d);
}

API err cudaDeviceReset(void)
{
    TIME(0, 0, 0);
    WAIT();
    return OK;
}

API err cudaDeviceCanAccessPeer(int *o, int a, int b)
{
    TIME(0, 0, 0);
    *o = 0;
    return OK;
}

API err cudaDeviceEnablePeerAccess(int a, unsigned f)
{
    TIME(0, 0, 0);
    return BAD(ENOSUP, "cudaDeviceEnablePeerAccess(%d)", a);
}

API err cudaDeviceGetAttribute(int *v, int a, int d)
{
    TIME(0, 0, 0);
    switch (a)
    {
    case 1: *v = 1024; break;
    case 10: *v = 32; break;
    case 16: *v = 64; break;
    case 21: *v = 16384; break;
    case 22:
    case 23: *v = 16384; break;
    case 24:
    case 25:
    case 26: *v = 2048; break;
    case 41:
    case 115: *v = 1; break;
    case 75: *v = 8; break;
    case 76: *v = 6; break;
    default: *v = 0;
    }
    LOG("attribute %d = %d", a, *v);
    return OK;
}

struct props /* cudaDeviceProp of CUDA 12.3 */
{
    char name[256], uuid[16], luid[8];
    unsigned node;
    size_t memory, shared;
    int regs, warp;
    size_t pitch;
    int threads, dim[3], grid[3], clock;
    size_t constants;
    int major, minor;
    size_t align, pitch_align;
    int overlap, units, timeout, integrated, map_host, mode, tex1d, tex1d_mip, tex1d_line, tex2d[2], tex2d_mip[2], tex2d_line[3],
        tex2d_gather[2], tex3d[3];
    int rest[(1032 - 512) / 4];
};

API err cudaGetDeviceProperties_v2(struct props *p, int d)
{
    TIME(0, 0, 0);
    if (!ready() || d) return BAD(101, "cudaGetDeviceProperties(device %d)", d);
    memset(p, 0, 1032);
    strcpy(p->name, gpu_name);
    memcpy(p->uuid, "KeyShotOnMetal00", 16);
    p->memory = gpu_memory;
    p->shared = 32768;
    p->warp = 32;
    p->pitch = 0x7fffffff;
    p->threads = 1024;
    p->dim[0] = p->dim[1] = p->dim[2] = 1024;
    p->grid[0] = p->grid[1] = p->grid[2] = 65535;
    p->clock = 1500000;
    p->constants = 65536;
    p->major = 8;
    p->minor = 6;
    p->align = 512;
    p->pitch_align = 32;
    p->units = 64;
    p->map_host = 1;
    p->tex1d = p->tex1d_mip = 16384;
    p->tex2d[0] = p->tex2d[1] = p->tex2d_mip[0] = p->tex2d_mip[1] = 16384;
    p->tex3d[0] = p->tex3d[1] = p->tex3d[2] = 2048;
    LOG("properties of %s asked", p->name);
    return OK;
}

static const char *code_text(err e, const char *name) /* an unknown code is shown with its number */
{
    static __thread char t[80];
    snprintf(t, sizeof(t), "%s %d", name, e);
    return t;
}

API const char *cudaGetErrorName(err e)
{
    switch (e)
    {
    case OK: return "cudaSuccess";
    case EINVAL_: return "cudaErrorInvalidValue";
    case ENOMEM_: return "cudaErrorMemoryAllocation";
    case ENODEV_: return "cudaErrorNoDevice";
    case 101: return "cudaErrorInvalidDevice";
    case EHANDLE: return "cudaErrorInvalidResourceHandle";
    case ENOSUP: return "cudaErrorNotSupported";
    }
    return code_text(e, "unknown CUDA error");
}

API const char *cudaGetErrorString(err e)
{
    switch (e)
    {
    case OK: return "no error";
    case EINVAL_: return "invalid value";
    case ENOMEM_: return "out of memory";
    case ENODEV_: return "no device";
    case 101: return "no such device";
    case EHANDLE: return "invalid handle";
    case ENOSUP: return "not supported by the Metal stand-in";
    }
    return code_text(e, "error");
}

API err cudaGetLastError(void)
{
    TIME(0, 0, 0);
    return OK;
}

/* every other driver function that KeyShot's denoiser module imports from nvcuda.dll: "no device", so that it stays off the CUDA
 * path as without a card */
API int ks_no_device(void) { return ENODEV_; }

API int WINAPI cuCtxGetCurrent(void **c)
{
    *c = ready() ? (void *)1 : NULL;
    return ready() ? 0 : 3;
}

/* ---- streams and events: everything has finished when a call returns */
API err cudaStreamCreateWithFlags(void **s, unsigned f)
{
    TIME(0, 0, 0);
    *s = malloc(8);
    return OK;
}

API err cudaStreamDestroy(void *s)
{
    TIME(0, 0, 0);
    WAIT();
    free(s);
    return OK;
}

API err cudaStreamSynchronize(void *s)
{
    TIME(0, 0, 0);
    return settled();
}

/* launch: the one that still ran when it was set, 0 none */
struct mark
{
    double t;
    LONG launch;
};

API err cudaEventCreateWithFlags(struct mark **e, unsigned f)
{
    TIME(0, 0, 0);
    *e = calloc(1, sizeof(**e));
    return OK;
}

API err cudaEventCreate(struct mark **e)
{
    TIME(0, 0, 0);
    return cudaEventCreateWithFlags(e, 0);
}

API err cudaEventDestroy(struct mark *e)
{
    TIME(0, 0, 0);
    free(e);
    return OK;
}

API err cudaEventRecord(struct mark *e, void *s)
{
    TIME(0, 0, 0);
    AcquireSRWLockExclusive(&launching);
    e->launch = started == ended ? 0 : started;
    e->t = tick();
    ReleaseSRWLockExclusive(&launching);
    return OK;
}

static err reached(struct mark *e)
{
    if (e->launch && e->launch == started && settled()) return 999; /* an earlier one has ended: the next launch waited for it */
    if (e->launch)
    {
        if (started - e->launch < 64) e->t = max(e->t, ends[e->launch & 63]);
        e->launch = 0;
    }
    return OK;
}

API err cudaEventSynchronize(struct mark *e)
{
    TIME(0, 0, 0);
    return reached(e);
}

API err cudaEventElapsedTime(float *ms, struct mark *a, struct mark *b)
{
    TIME(0, 0, 0);
    if (reached(a) || reached(b)) return 999;
    *ms = (float)(b->t - a->t);
    return OK;
}

/* ---- the two CUDA programs (they remove outliers for the denoiser): not run */
struct dim3
{
    unsigned x, y, z;
};

static __thread struct
{
    struct dim3 g, b;
    size_t m;
    void *s;
} call;

static struct
{
    const void *fn;
    const char *name;
} kernels[16];

static int nkernels;

API void **__cudaRegisterFatBinary(void *f)
{
    static void *h;
    return &h;
}

API void __cudaRegisterFatBinaryEnd(void **h) {}

API void __cudaUnregisterFatBinary(void **h) {}

API void __cudaRegisterFunction(
    void **h, const char *fn, char *dev, const char *name, int l, void *t, void *b, void *g, void *s, int *w)
{
    if (nkernels < 16)
    {
        kernels[nkernels].fn = fn;
        kernels[nkernels++].name = name;
    }
}

API unsigned __cudaPushCallConfiguration(struct dim3 g, struct dim3 b, size_t m, void *s)
{
    call.g = g;
    call.b = b;
    call.m = m;
    call.s = s;
    return 0;
}

API err __cudaPopCallConfiguration(struct dim3 *g, struct dim3 *b, size_t *m, void **s)
{
    *g = call.g;
    *b = call.b;
    *m = call.m;
    *s = call.s;
    return OK;
}

API err cudaLaunchKernel_ptsz(const void *fn, struct dim3 g, struct dim3 b, void **args, size_t m, void *s)
{
    TIME(0, 0, 0);
    WAIT();
    int i;
    static int told;
    for (i = 0; i < nkernels && kernels[i].fn != fn; i++);
    if (!told++) SAY("CUDA program %s is skipped", i < nkernels ? kernels[i].name : "?");
    return OK;
}

API int curandCreateGenerator(uint64_t **g, int type)
{
    TIME(0, 0, 0);
    *g = calloc(1, 8);
    **g = 0x9e3779b97f4a7c15ull;
    return 0;
}

API int curandSetPseudoRandomGeneratorSeed(uint64_t *g, unsigned long long s)
{
    TIME(0, 0, 0);
    *g = s * 0x9e3779b97f4a7c15ull + 0x1234567;
    return 0;
}

API int curandSetStream(uint64_t *g, void *s)
{
    TIME(0, 0, 0);
    return 0;
}

static float uniform(uint64_t s)
{
    uint64_t z = s;
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ z >> 27) * 0x94d049bb133111ebull;
    z ^= z >> 31;
    return ((float)(z >> 40) + 0.5f) / 16777216.0f;
}

struct noise
{
    uint64_t start;
    float *p, mean, dev;
    size_t from, to;
};

static DWORD WINAPI noise_part(void *x) /* number i needs only its place in the row, so any thread can make it */
{
    const struct noise *w = x;
    size_t i;
    uint64_t s = w->start + 2 * w->from * 0x9e3779b97f4a7c15ull;
    for (i = w->from; i < w->to; i++)
    {
        float u = uniform(s += 0x9e3779b97f4a7c15ull), v = uniform(s += 0x9e3779b97f4a7c15ull);
        w->p[i] = w->mean + w->dev * sqrtf(-2 * logf(u)) * cosf(6.2831853f * v);
    }
    return 0;
}

API int curandGenerateNormal(uint64_t *g, float *out, size_t n, float mean, float dev)
{
    TIME(n * 4, out, 0);
    WAIT();

    enum
    {
        MOST = 8
    };
    struct noise w[MOST];
    HANDLE t[MOST];
    float *p = host(out);
    int k = n < 1 << 18 ? 1 : MOST, i;
    for (i = 0; i < k; i++)
    {
        w[i] = (struct noise){ *g, p, mean, dev, n * i / k, n * (i + 1) / k };
        t[i] = i ? CreateThread(NULL, 0, noise_part, w + i, 0, NULL) : NULL;
    }
    noise_part(w);
    for (i = 1; i < k; i++)
        if (t[i])
        {
            WaitForSingleObject(t[i], INFINITE);
            CloseHandle(t[i]);
        }
        else
            noise_part(w + i);
    *g += 2 * n * 0x9e3779b97f4a7c15ull;
    return 0;
}

/* ---- OptiX 8.0 */
typedef void (*log_fn)(unsigned, const char *, const char *, void *);

struct module
{
    uint64_t number;
};

struct group
{
    int kind;
    uint32_t first, second;
};

struct pipe
{
    uint64_t number;
};

static int tell(char *log, size_t *size, const char *text)
{
    if (log && size && *size)
    {
        snprintf(log, *size, "%s", text);
        *size = strlen(text) + 1;
    }
    else if (size)
        *size = strlen(text) + 1;
    return 0;
}

static const char *ox_name(int e) { return e ? "OPTIX_ERROR" : "OPTIX_SUCCESS"; }

static const char *ox_text(int e) { return e ? "error in the Metal stand-in for OptiX (see the log)" : "Success"; }

static int ox_context(void *cu, const void *options, void **ctx)
{
    *ctx = calloc(1, 64);
    LOG("OptiX context");
    return ready() ? 0 : BAD(OX_UNKNOWN, "OptiX context: no device");
}

static int ox_destroy(void *p)
{
    free(p);
    return 0;
}

static int ox_logger(void *ctx, log_fn f, void *data, unsigned level) { return 0; }

static int ox_cache(void *ctx, const char *path) { return 0; }

static int ox_module(
    void *ctx, const void *mo, const void *po, const char *text, size_t n, char *log, size_t *logn, struct module **out)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_MODULE, .a = { n }, .p = { (void *)text } };
    if (mac(&q))
    {
        tell(log, logn, "this program was not translated");
        return BAD(OX_COMPILE, "OptiX program of %llu bytes was not translated", (unsigned long long)n);
    }
    *out = malloc(sizeof(**out));
    (*out)->number = q.r[0];
    tell(log, logn, "");
    LOG("module %llu, %d bound values", (unsigned long long)q.r[0], *(int *)((char *)mo + 24));
    return 0;
}

struct gdesc
{
    int kind;
    unsigned flags;

    struct
    {
        struct module *m;
        const char *name;
    } e[3];
};

static uint32_t program(struct module *m, const char *name)
{
    struct ks_req q = { KS_PROGRAM, .p = { (void *)name } };
    if (!m || !name) return 0;
    q.a[0] = m->number;
    return mac(&q) ? 0 : (uint32_t)q.r[0];
}

static int ox_group(void *ctx, const struct gdesc *d, unsigned n, const void *o, char *log, size_t *logn, struct group **out)
{
    TIME(0, 0, 0);
    WAIT();
    unsigned i;
    for (i = 0; i < n; i++, d++)
    {
        struct group *g = out[i] = calloc(1, sizeof(*g));
        g->kind = d->kind;
        g->first = program(d->e[0].m, d->e[0].name);
        if (d->kind == 0x2424)
        {
            if (d->e[1].m) SAY("any-hit program %s is ignored", d->e[1].name);
            g->second = program(d->e[2].m, d->e[2].name);
        }
        if (d->kind == 0x2425 && d->e[1].m) SAY("continuation callable %s is ignored", d->e[1].name);
        LOG("group %x: %s = %u, %u", d->kind, d->e[0].name ? d->e[0].name : "-", g->first, g->second);
    }
    tell(log, logn, "");
    return 0;
}

static int ox_group_stack(struct group *g, unsigned *s, void *p)
{
    TIME(0, 0, 0);
    int i;
    for (i = 0; i < 7; i++) s[i] = 1024;
    return 0;
}

static int ox_pipeline(
    void *ctx, const int *po, const unsigned *lo, struct group *const *g, unsigned n, char *log, size_t *logn, struct pipe **out)
{
    TIME(0, 0, 0);
    WAIT();
    uint32_t *p = calloc(2 * n + 1, 4);
    char why[512] = "";
    struct ks_req q = { KS_PIPELINE, .a = { 2 * n, min(2 * lo[0] + 4, 12) }, .p = { p, why } };
    unsigned i;
    int bad;
    for (i = 0; i < n; i++)
    {
        p[2 * i] = g[i]->first;
        p[2 * i + 1] = g[i]->second;
    }
    LOG("pipeline: %u groups, trace depth %u, motion blur %d, graph %x, payload %d, attributes %d, params %s", n, lo[0], po[0],
        po[1], po[2], po[3], *(char **)(po + 6));
    bad = mac(&q);
    free(p);
    tell(log, logn, why);
    if (bad) return BAD(OX_LINK, "OptiX pipeline of %u groups: %s", n, why);
    *out = malloc(sizeof(**out));
    (*out)->number = q.r[0];
    return 0;
}

static int ox_pipeline_destroy(struct pipe *p)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_PIPELINE_FREE, .a = { p->number } };
    mac(&q);
    free(p);
    return 0;
}

static int ox_stack(void *p, unsigned a, unsigned b, unsigned c, unsigned d)
{
    TIME(0, 0, 0);
    LOG("stack %u %u %u, graph depth %u", a, b, c, d);
    return 0;
}

struct tri
{
    const uint64_t *vertices;
    unsigned nv, vf, vs;
    uint64_t indices;
    unsigned ni, xf, xs;
    uint64_t pre;
    const unsigned *flags;
    unsigned records;
    uint64_t offsets;
    unsigned osize, ostride, first;
};

struct box
{
    const uint64_t *boxes;
    unsigned n, stride;
    const unsigned *flags;
    unsigned records;
    uint64_t offsets;
    unsigned osize, ostride, first;
};

struct insts
{
    uint64_t p;
    unsigned n, stride;
};

struct input
{
    int type;

    union
    {
        struct tri t;
        struct box b;
        struct insts i;
        char pad[1024];
    } u;
};

struct options
{
    unsigned flags;
    int operation;
    unsigned short keys, mflags;
    float t0, t1;
};

static int ox_usage(void *ctx, const struct options *o, const struct input *in, unsigned n, size_t *s)
{
    TIME(0, 0, 0);
    s[0] = 128;
    s[1] = 128;
    s[2] = 128;
    return 0;
}

struct emit
{
    uint64_t to;
    int type;
};

static int ox_build(void *ctx, void *st, const struct options *o, const struct input *in, unsigned n, uint64_t tmp, size_t ntmp,
    uint64_t out, size_t nout, uint64_t *handle, const struct emit *emit, unsigned nemit)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { 0 };
    unsigned i;
    int bad;
    if (o->keys > 1) SAY("motion blur (%u keys): only the first position is used", o->keys);
    if (in->type == 0x2143)
    {
        q.op = KS_BUILD_TOP;
        q.a[0] = in->u.i.p;
        q.a[1] = in->u.i.n;
        q.a[2] = in->u.i.stride;
        q.a[3] = out;
        bad = mac(&q);
    }
    else
    {
        struct ks_geom *g = calloc(n, sizeof(*g));
        q.op = KS_BUILD;
        q.a[0] = n;
        q.a[1] = out;
        q.p[0] = g;
        for (i = 0; i < n; i++)
        {
            const struct input *x = in + i;
            unsigned records = x->type == 0x2141 ? x->u.t.records : x->u.b.records;
            if (x->type == 0x2141)
            {
                g[i] = (struct ks_geom){ 0, x->u.t.indices ? x->u.t.ni : x->u.t.nv / 3, x->u.t.vertices[0],
                    x->u.t.vs ? x->u.t.vs : 12, x->u.t.nv, x->u.t.indices, x->u.t.xs, x->u.t.xf == 0x2102 };
                if (x->u.t.vf != 0x2121 || x->u.t.pre || x->u.t.first)
                    SAY("triangles: format %x, transform %d, first %u are not handled", x->u.t.vf, x->u.t.pre != 0, x->u.t.first);
            }
            else if (x->type == 0x2142)
                g[i] = (struct ks_geom){ 1, x->u.b.n, x->u.b.boxes[0], x->u.b.stride ? x->u.b.stride : 24 };
            else
            {
                free(g);
                return BAD(OX_NOSUP, "shape type %x is not handled", x->type);
            }
            if (records > 1) SAY("%u materials within one shape: only the first is used", records);
        }
        LOG("shape: %u inputs, %u primitives", n, g[0].count);
        bad = mac(&q);
        free(g);
    }
    if (bad) return BAD(OX_UNKNOWN, "OptiX shape: type %x, %u inputs", in->type, n);
    *handle = q.r[0];
    for (i = 0; i < nemit; i++)
    {
        if (emit[i].type == 0x2181)
            *(uint64_t *)host((void *)emit[i].to) = 128;
        else
            SAY("property %x is not handled", emit[i].type);
    }
    return 0;
}

static int ox_compact(void *ctx, void *st, uint64_t in, uint64_t out, size_t n, uint64_t *handle)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_MOVE, .a = { in, out } };
    if (mac(&q)) return BAD(OX_INVALID, "OptiX compact %llx to %llx", (unsigned long long)in, (unsigned long long)out);
    *handle = q.r[0];
    return 0;
}

static int ox_header(const struct group *g, uint32_t *h)
{
    TIME(0, 0, 0);
    memset(h, 0, 32);
    h[0] = g->first;
    h[1] = g->second;
    return 0;
}

struct sbt
{
    uint64_t raygen, exception, miss;
    unsigned miss_stride, misses;
    uint64_t hit;
    unsigned hit_stride, hits;
    uint64_t call;
    unsigned call_stride, calls;
};

/* where the time goes, every 50 launches: launch = GPU and waiting for it, picture = handing it to OpenGL, copies = cudaMemcpy,
 * what is left = KeyShot itself */
static void measure(double gpu, double all)
{
    sum_gpu += gpu;
    sum_launch += all;
    if (!counted) since = tick() - all;
    if (++counted < 50) return;
    double t = tick() - since;
    LOG("50 launches in %.0f ms: GPU busy %.0f%%, launch %.1f ms each, picture %.1f ms each, copies %.1f ms and %.1f MB each", t,
        100 * sum_gpu / t, sum_launch / 50, sum_picture / 50, sum_copy / 50, sum_bytes / 50e6);
    sum_copy = sum_bytes = sum_gpu = sum_launch = sum_picture = 0;
    counted = 0;
}

static int ox_launch(
    struct pipe *p, void *st, uint64_t params, size_t size, const struct sbt *s, unsigned w, unsigned h, unsigned d)
{
    TIME(0, 0, 0);
    struct ks_launch l = { p->number, params, size, s->raygen, s->miss, s->hit, s->call, s->miss_stride, s->hit_stride,
        s->call_stride, w, h, s->hits };
    char why[512] = "";
    struct ks_req q = { KS_LAUNCH, .p = { &l, why } };
    int bad;
    if (d > 1) SAY("launch of depth %u: only the first layer", d);
    if (settled()) return OX_UNKNOWN;
    AcquireSRWLockExclusive(&launching);
    settle_locked(); /* one at a time */
    began = tick();
    q.a[0] = !together;
    bad = mac(&q);
    started++;
    if (!started) started++;
    snprintf(about, sizeof(about), "launch %u x %u, %llu bytes of parameters, %u hit, %u miss, %u callable records", w, h,
        (unsigned long long)size, s->hits, s->misses, s->calls);
    if (bad) strcpy(late_why, why);
    if (bad || !(q.r[1] & KS_RUNNING))
    {
        finished(q.r[0] / 1000.0, bad);
        late = 0;
    }
    _t.bytes = (uint64_t)w * h;
    _t.a = (uint64_t)(last_gpu * 1000);
    _t.b = q.r[1] & ~KS_RUNNING;
    ReleaseSRWLockExclusive(&launching);
    return bad ? BAD(OX_UNKNOWN, "OptiX launch %u x %u: %s", w, h, why) : 0;
}

/* ---- the denoiser: Intel's Open Image Denoise, the copy that comes with KeyShot. It works on the CPU, on the same memory as the
 * GPU. */
/* OptixImage2D */
struct image
{
    uint64_t data;
    unsigned w, h, row, pixel, format;
};

struct layer
{
    struct image in, previous, out;
    unsigned type;
};

struct guide
{
    struct image albedo, normal, flow, previous, internal, trust;
};

struct denoise_params
{
    uint64_t intensity;
    float blend;
    uint64_t average;
    unsigned previous;
};

struct denoiser
{
    unsigned albedo, normal, w, h;
    void *filter;
};

static struct
{
    void *dev;
    void *(*NewDevice)(int);
    void (*CommitDevice)(void *);
    void *(*NewFilter)(void *, const char *);
    void (*ReleaseFilter)(void *);
    void (*CommitFilter)(void *);
    void (*ExecuteFilter)(void *);
    void (*SetFilterBool)(void *, const char *, unsigned char);
    void (*SetFilterInt)(void *, const char *, int);
    int (*GetDeviceError)(void *, const char **);
    void (*SetSharedFilterImage)(void *, const char *, void *, int, size_t, size_t, size_t, size_t, size_t);
    void (*UnsetFilterImage)(void *, const char *);
} dn;

static int dn_open(void)
{
    HMODULE m;
    const char *why = NULL;
    if (dn.dev) return 1;
    if (!(m = LoadLibraryA("OpenImageDenoise.dll")))
    {
        SAY("OpenImageDenoise.dll was not found (%lu)", GetLastError());
        return 0;
    }
#define GET(n)                                               \
    if (!(*(FARPROC *)&dn.n = GetProcAddress(m, "oidn" #n))) \
    {                                                        \
        SAY("oidn" #n " is missing");                        \
        return 0;                                            \
    }
    GET(NewDevice)
    GET(CommitDevice)
    GET(NewFilter) GET(ReleaseFilter) GET(CommitFilter) GET(ExecuteFilter) GET(SetFilterBool) GET(SetFilterInt)
        GET(GetDeviceError) GET(SetSharedFilterImage) GET(UnsetFilterImage)
#undef GET
            int e;
    dn.dev = dn.NewDevice(1 /* CPU */);
    if (dn.dev) dn.CommitDevice(dn.dev);
    if ((e = dn.GetDeviceError(dn.dev, &why)) || !dn.dev)
    {
        SAY("Open Image Denoise: error %d, %s", e, why ? why : "no device");
        dn.dev = NULL;
        return 0;
    }
    LOG("Open Image Denoise is ready");
    return 1;
}

static int dn_helper; /* the helper on the Mac's GPU works */

/* 32-bit float with 4 or 3 parts */
static int pixel(const struct image *i)
{
    return i->pixel ? i->pixel : i->format == 0x2204 ? 16 : i->format == 0x2203 ? 12 : 0;
}

static int dn_create(void *ctx, int kind, const unsigned *o, struct denoiser **out)
{
    TIME(0, 0, 0);
    WAIT();
    char text[512] = "";
    struct ks_req q = { KS_DENOISE_OPEN, .p = { NULL, text } };
    char v[8];
    setting("KSGPU_DENOISE_CPU", v, sizeof(v));
    dn_helper = !atoi(v) && !mac(&q);
    if (dn_helper)
        LOG("%s", text);
    else
        SAY("denoiser helper: %s; KeyShot's own library on the CPU instead", *v ? "switched off" : text);
    if (!dn_helper && !dn_open()) return BAD(OX_NOSUP, "denoiser: Open Image Denoise does not work");
    *out = calloc(1, sizeof(**out));
    (*out)->albedo = o[0];
    (*out)->normal = o[1];
    LOG("denoiser of kind %x, albedo %u, normal %u, alpha %u", kind, o[0], o[1], o[2]);
    return 0;
}

static int dn_destroy(struct denoiser *d)
{
    TIME(0, 0, 0);
    WAIT();
    if (d)
    {
        if (d->filter) dn.ReleaseFilter(d->filter);
        free(d);
    }
    return 0;
}

static int dn_sizes(struct denoiser *d, unsigned w, unsigned h, void *out)
{
    TIME(0, 0, 0);
    uint64_t *s = out;
    unsigned *u = (unsigned *)(s + 3);
    s[0] = s[1] = s[2] = 256;
    u[0] = 0;
    u[1] = u[2] = 256;
    u[3] = 0;
    return 0;
}

static int dn_setup(struct denoiser *d, void *st, unsigned w, unsigned h, uint64_t state, size_t ns, uint64_t scratch, size_t n)
{
    TIME(0, 0, 0);
    WAIT();
    d->w = w;
    d->h = h;
    return 0;
}

static int dn_intensity(struct denoiser *d, void *st, const struct image *i, uint64_t out, uint64_t scratch, size_t n)
{
    TIME(0, 0, 0);
    WAIT();
    int px = pixel(i), row = i->row ? i->row : i->w * px, c = 0;
    const char *p = host((void *)i->data);
    float *o = host((void *)out);
    double sum = 0;
    unsigned x, y;
    if (!px || !p || !o) return BAD(OX_INVALID, "denoiser: brightness of a picture of format %x", i->format);
    for (y = 0; y < i->h; y += 4)
        for (x = 0; x < i->w; x += 4)
        {
            const float *v = (const float *)(p + (size_t)y * row + (size_t)x * px);
            float l = 0.212586f * v[0] + 0.715170f * v[1] + 0.072200f * v[2];
            if (l > 1e-8f && l < 1e30f)
            {
                sum += log2f(l);
                c++;
            }
        }
    *o = c ? 0.18f / exp2f((float)(sum / c)) : 1.0f;
    return 0;
}

static int dn_picture(struct denoiser *d, const char *name, const struct image *i, unsigned w, unsigned h)
{
    int px = pixel(i);
    char *p = i->data ? host((void *)i->data) : NULL;
    if (!px || !p || i->w != w || i->h != h) return 0;
    dn.SetSharedFilterImage(d->filter, name, p, 3 /* three floats */, w, h, 0, px, i->row ? i->row : (size_t)w * px);
    return 1;
}

static int dn_invoke(struct denoiser *d, void *st, const struct denoise_params *p, uint64_t state, size_t ns,
    const struct guide *g, const struct layer *l, unsigned n, unsigned ox, unsigned oy, uint64_t scratch, size_t nsc)
{
    TIME(0, 0, 0);
    WAIT();
    unsigned w = l->in.w, h = l->in.h, x, y;
    int a, b, pi = pixel(&l->in), po = pixel(&l->out);
    const char *why = NULL;
    double t = tick();
    char *in, *out;
    float *keep = NULL, k = p->blend;
    if (n != 1 || ox || oy) return BAD(OX_NOSUP, "denoiser: %u layers at %u, %u", n, ox, oy);
    if (dn_helper)
    {
#define PIC(i)                                                                            \
    {                                                                                     \
        host((void *)(i).data), (i).row ? (i).row : (uint64_t)w *pixel(&(i)), pixel(&(i)) \
    }
        struct ks_denoise k = { PIC(l->in), { 0 }, { 0 }, PIC(l->out), w, h, 6, 0, p->blend };
        char text[512] = "";
        struct ks_req q = { KS_DENOISE, .p = { &k, text } };
        char v[8];
        if (!l->in.data || !l->out.data || !pi || !po || l->out.w != w || l->out.h != h)
            return BAD(OX_INVALID, "denoiser: picture %u x %u of format %x", w, h, l->in.format);
        if (d->albedo && g->albedo.data && pixel(&g->albedo) && g->albedo.w == w && g->albedo.h == h)
        {
            struct ks_pic x = PIC(g->albedo);
            k.albedo = x;
        }
        if (k.albedo.mem && d->normal && g->normal.data && pixel(&g->normal) && g->normal.w == w && g->normal.h == h)
        {
            struct ks_pic x = PIC(g->normal);
            k.normal = x;
        }
        setting("KSGPU_DENOISE", v, sizeof(v));
        if (*v) k.quality = atoi(v); /* 4 fast, 5 balanced, 6 high */
        if (mac(&q)) return BAD(OX_UNKNOWN, "denoiser: %s", text);
        LOG("denoised %u x %u in %.1f ms (GPU %.1f), albedo %d, normal %d, blend %.2f", w, h, tick() - t, q.r[0] / 1000.0,
            k.albedo.mem != NULL, k.normal.mem != NULL, p->blend);
        return 0;
    }
    /* 4 fast, 5 balanced, 6 high */
    if (!d->filter)
    {
        d->filter = dn.NewFilter(dn.dev, "RT");
        dn.SetFilterBool(d->filter, "hdr", 1);
        {
            char v[8];
            setting("KSGPU_DENOISE", v, sizeof(v));
            dn.SetFilterInt(d->filter, "quality", *v ? atoi(v) : 5);
        }
    }
    a = d->albedo && dn_picture(d, "albedo", &g->albedo, w, h);
    b = a && d->normal && dn_picture(d, "normal", &g->normal, w, h);
    if (!a) dn.UnsetFilterImage(d->filter, "albedo");
    if (!b) dn.UnsetFilterImage(d->filter, "normal");
    if (!dn_picture(d, "color", &l->in, w, h) || !dn_picture(d, "output", &l->out, w, h))
        return BAD(OX_INVALID, "denoiser: picture %u x %u of format %x", w, h, l->in.format);
    in = host((void *)l->in.data);
    out = host((void *)l->out.data);
    size_t ri = l->in.row ? l->in.row : (size_t)w * pi, ro = l->out.row ? l->out.row : (size_t)w * po;
    if (k > 0 && in == out)
    {
        keep = malloc(ri * h);
        memcpy(keep, in, ri * h);
        in = (char *)keep;
    }
    dn.CommitFilter(d->filter);
    dn.ExecuteFilter(d->filter);
    if (dn.GetDeviceError(dn.dev, &why))
    {
        free(keep);
        return BAD(OX_UNKNOWN, "denoiser: %s", why);
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) /* alpha stays as it was; blend 1 = the picture as it came */
        {
            const float *f = (const float *)(in + y * ri + (size_t)x * pi);
            float *o = (float *)(out + y * ro + (size_t)x * po);
            if (k > 0)
            {
                o[0] += (f[0] - o[0]) * k;
                o[1] += (f[1] - o[1]) * k;
                o[2] += (f[2] - o[2]) * k;
            }
            if (po >= 16 && pi >= 16) o[3] = f[3];
        }
    free(keep);
    LOG("denoised %u x %u in %.0f ms, albedo %d, normal %d, blend %.2f", w, h, tick() - t, a, b, k);
    return 0;
}

/* for OpenImageDenoise.dll (oidn_pe.c): one picture, 0 = done */
API int ks_denoise_picture(struct ks_denoise *k, char *text, double *ms)
{
    TIME(0, 0, 0);
    WAIT();
    struct ks_req q = { KS_DENOISE, .p = { k, text } };
    double t = tick();
    *text = 0;
    if (!ready())
    {
        strcpy(text, "no way to the GPU");
        return 1;
    }
    int e = mac(&q);
    *ms = tick() - t;
    return e;
}

static int ox_none(void) { return BAD(OX_NOSUP, "an OptiX function that is not there was called"); }

API int optixQueryFunctionTable(int abi, unsigned nopt, void *keys, const void **values, void **t, size_t size)
{
    int i;
    LOG("OptiX interface %d, %llu bytes", abi, (unsigned long long)size);
    if (abi != 87) return BAD(OX_ABI, "OptiX interface %d", abi);
    if (size != 48 * sizeof(void *)) return BAD(OX_SIZE, "OptiX table of %llu bytes", (unsigned long long)size);
    if (!ready()) return BAD(OX_UNKNOWN, "OptiX: no device");
    for (i = 0; i < 48; i++) t[i] = (void *)ox_none;
    t[0] = (void *)ox_name;
    t[1] = (void *)ox_text;
    t[2] = (void *)ox_context;
    t[3] = (void *)ox_destroy;
    t[5] = (void *)ox_logger;
    t[7] = (void *)ox_cache;
    t[12] = (void *)ox_module;
    t[15] = (void *)ox_destroy;
    t[40] = (void *)dn_create;
    t[41] = (void *)dn_destroy;
    t[42] = (void *)dn_sizes;
    t[43] = (void *)dn_setup;
    t[44] = (void *)dn_invoke;
    t[45] = (void *)dn_intensity;
    t[18] = (void *)ox_group;
    t[19] = (void *)ox_destroy;
    t[20] = (void *)ox_group_stack;
    t[21] = (void *)ox_pipeline;
    t[22] = (void *)ox_pipeline_destroy;
    t[23] = (void *)ox_stack;
    t[24] = (void *)ox_usage;
    t[25] = (void *)ox_build;
    t[29] = (void *)ox_compact;
    t[38] = (void *)ox_header;
    t[39] = (void *)ox_launch;
    return 0;
}
