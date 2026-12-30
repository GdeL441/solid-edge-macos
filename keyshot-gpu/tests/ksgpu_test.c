/* The stand-ins from KeyShot's side, without KeyShot: a small scene (two instances of a square, a texture, a direct callable, a
 * second ray from the hit program) whose picture is known in advance.   ksgpu_test.exe test.ptx [size] */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#define DL __declspec(dllimport)

struct desc
{
    int x, y, z, w, f;
};

struct dim
{
    size_t w, h, d;
};

DL int cudaGetDeviceCount(int *);
DL int cudaMalloc(void **, size_t);
DL int cudaFree(void *);
DL int cudaMemcpy(void *, const void *, size_t, int);
DL int cudaGetDeviceProperties_v2(void *, int);
DL int cudaMallocArray(void **, const struct desc *, size_t, size_t, unsigned);
DL int cudaMemsetAsync(void *, int, size_t, void *);
DL int cudaEventCreateWithFlags(void **, unsigned);
DL int cudaEventRecord(void *, void *);
DL int cudaEventSynchronize(void *);
DL int cudaEventElapsedTime(float *, void *, void *);
DL int cudaMemcpy2DToArray(void *, size_t, size_t, const void *, size_t, size_t, size_t, int);
DL int cudaCreateTextureObject(uint64_t *, const void *, const void *, const void *);
DL int cudaMemGetInfo(size_t *, size_t *);
typedef int (*fn)();
#define CHECK(e)                                                  \
    do                                                            \
    {                                                             \
        int x_ = (e);                                             \
        if (x_)                                                   \
        {                                                         \
            printf("FAILED line %d: %d  %s\n", __LINE__, x_, #e); \
            return 1;                                             \
        }                                                         \
    } while (0)

static uint64_t up(const void *p, size_t n)
{
    void *d = NULL;
    if (cudaMalloc(&d, n) || cudaMemcpy(d, p, n, 1)) return 0;
    return (uint64_t)d;
}

static double now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart / f.QuadPart;
}

int main(int argc, char **argv)
{
    static void *T[48];
    static char prop[1100], log[4096], ptx[65536];
    size_t ln, n, W = argc > 2 ? atoi(argv[2]) : 512, i, fr, tot;
    int dev = 0;
    fn q;
    void *ctx;
    FILE *f = fopen(argv[1], "rb");
    double t0;
    if (!f) return 1;
    n = fread(ptx, 1, sizeof(ptx) - 1, f);
    fclose(f);
    CHECK(cudaGetDeviceCount(&dev));
    CHECK(cudaGetDeviceProperties_v2(prop, 0));
    CHECK(cudaMemGetInfo(&fr, &tot));
    printf("device: %s, %llu of %llu MB free\n", prop, (unsigned long long)fr >> 20, (unsigned long long)tot >> 20);
    q = (fn)GetProcAddress(LoadLibraryA("nvoptix.dll"), "optixQueryFunctionTable");
    if (!q)
    {
        printf("no nvoptix.dll\n");
        return 1;
    }
    CHECK(((int (*)(int, unsigned, void *, void *, void *, size_t))q)(87, 0, 0, 0, T, sizeof(T)));
    CHECK(((int (*)(void *, void *, void **))T[2])(NULL, NULL, &ctx));
    int mo[16] = { 0 }, po[16] = { 0 };
    void *mod;
    ln = sizeof(log);
    CHECK(
        ((int (*)(void *, void *, void *, char *, size_t, char *, size_t *, void **))T[12])(ctx, mo, po, ptx, n, log, &ln, &mod));

    struct
    {
        int kind;
        unsigned fl;

        struct
        {
            void *m;
            const char *n;
        } e[3];
    } g[6] = { { 0x2421, 0, { { mod, "__raygen__test" } } }, { 0x2422, 0, { { mod, "__miss__test" } } },
        { 0x2422, 0, { { mod, "__miss__shadow" } } }, { 0x2424, 0, { { mod, "__closesthit__test" } } },
        { 0x2424, 0, { { mod, "__closesthit__shadow" } } }, { 0x2425, 0, { { mod, "__direct_callable__test" } } } };

    void *G[6], *pipe;
    unsigned lo[4] = { 2 };
    ln = sizeof(log);
    CHECK(((int (*)(void *, void *, unsigned, void *, char *, size_t *, void **))T[18])(ctx, g, 6, NULL, log, &ln, G));
    ln = sizeof(log);
    *(const char **)(po + 6) = "gpu_scene";
    t0 = now();
    if (((int (*)(void *, void *, void *, void **, unsigned, char *, size_t *, void **))T[21])(
            ctx, po, lo, G, 6, log, &ln, &pipe))
    {
        printf("pipeline: %s\n", log);
        return 1;
    }
    printf("pipeline in %.2f s\n", now() - t0);
    /* a square of side 1 around the origin, two triangles */
    float v[] = { -.5f, -.5f, 0, .5f, -.5f, 0, .5f, .5f, 0, -.5f, .5f, 0 };
    unsigned x[] = { 0, 1, 2, 0, 2, 3 };
    uint64_t dv = up(v, sizeof(v)), dx = up(x, sizeof(x)), gas, ias;
    unsigned fl = 0;

    static struct
    {
        int type;

        union
        {
            struct
            {
                const uint64_t *v;
                unsigned nv, vf, vs;
                uint64_t x;
                unsigned nx, xf, xs;
                uint64_t pre;
                const unsigned *fl;
                unsigned rec;
            } t;

            struct
            {
                uint64_t p;
                unsigned n, s;
            } i;

            char pad[1024];
        } u;
    } in;

    struct
    {
        unsigned fl;
        int op;
        short k, mf;
        float a, b;
    } bo = { 0, 0x2161 };

    size_t sz[3];
    char zero[256] = { 0 };
    uint64_t cs = up(zero, 8), c2;
    in.type = 0x2141;
    in.u.t.v = &dv;
    in.u.t.nv = 4;
    in.u.t.vf = 0x2121;
    in.u.t.vs = 12;
    in.u.t.x = dx;
    in.u.t.nx = 2;
    in.u.t.xf = 0x2103;
    in.u.t.xs = 12;
    in.u.t.fl = &fl;
    in.u.t.rec = 1;
    CHECK(((int (*)(void *, void *, void *, unsigned, size_t *))T[24])(ctx, &bo, &in, 1, sz));
    void *o1, *o2, *o3;
    CHECK(cudaMalloc(&o1, sz[0]));
    CHECK(cudaMalloc(&o2, sz[0]));
    CHECK(cudaMalloc(&o3, sz[0]));

    struct
    {
        uint64_t to;
        int type;
    } em = { cs, 0x2181 };

    typedef int (*build)(
        void *, void *, void *, void *, unsigned, uint64_t, size_t, uint64_t, size_t, uint64_t *, void *, unsigned);
    CHECK(((build)T[25])(ctx, 0, &bo, &in, 1, 0, 0, (uint64_t)o1, sz[0], &gas, &em, 1));
    CHECK(cudaMemcpy(&c2, (void *)cs, 8, 2));
    CHECK(((int (*)(void *, void *, uint64_t, uint64_t, size_t, uint64_t *))T[29])(ctx, 0, gas, (uint64_t)o2, c2, &gas));
    CHECK(cudaFree(o1));

    struct
    {
        float t[12];
        unsigned id, sbt, mask, fl;
        uint64_t h;
        unsigned pad[2];
    } inst[3] = { { { 1, 0, 0, -.4f, 0, 1, 0, 0, 0, 0, 1, 1 }, 5, 0, 255, 0, gas },
        { { .8f, 0, 0, .1f, 0, .8f, 0, .2f, 0, 0, 1, 2 }, 6, 2, 255, 0, gas },
        { { 9, 0, 0, 0, 0, 9, 0, 0, 0, 0, 1, -1 }, 7, 2, 0, 0, gas } };

    in.type = 0x2143;
    in.u.i.p = up(inst, sizeof(inst));
    in.u.i.n = 3;
    in.u.i.s = 0;
    CHECK(((build)T[25])(ctx, 0, &bo, &in, 1, 0, 0, (uint64_t)o3, sz[0], &ias, 0, 0));
    static float px[64][4];
    for (i = 0; i < 64; i++)
    {
        px[i][0] = (float)(i % 8);
        px[i][1] = (float)(i / 8);
        px[i][2] = .5f;
        px[i][3] = -1;
    }
    struct desc cd = { 32, 32, 32, 32, 2 };
    void *arr;
    uint64_t tex;
    CHECK(cudaMallocArray(&arr, &cd, 8, 8, 0));
    CHECK(cudaMemcpy2DToArray(arr, 0, 0, px, 128, 128, 8, 1));

    struct
    {
        int type;
        void *a;
        int pad[30];
    } res = { 0, arr };

    int td[18] = { 1, 1, 1, 0 };
    td[10] = 1;
    CHECK(cudaCreateTextureObject(&tex, &res, td, NULL));

    static struct
    {
        unsigned head[8];
        unsigned data[4];
    } R[8];

    int order[8] = { 0, 1, 2, 3, 4, 3, 4, 5 };
    for (i = 0; i < 8; i++)
    {
        CHECK(((int (*)(void *, void *))T[38])(G[order[i]], R + i));
        R[i].data[0] = (unsigned)i;
    }
    uint64_t rec = up(R, sizeof(R));
    unsigned S = sizeof(R[0]);

    struct
    {
        uint64_t rg, ex, ms;
        unsigned mst, mc;
        uint64_t hg;
        unsigned hst, hc;
        uint64_t cl;
        unsigned cst, cc;
    } sbt = { rec, 0, rec + S, S, 2, rec + 3 * S, S, 4, rec + 6 * S, S, 2 };

    void *img;
    CHECK(cudaMalloc(&img, W * W * 32));

    struct
    {
        uint64_t h, out, tex, pad[5];
    } par = { ias, (uint64_t)img, tex };

    uint64_t dp = up(&par, sizeof(par));
    typedef int (*launch)(void *, void *, uint64_t, size_t, void *, unsigned, unsigned, unsigned);
    CHECK(((launch)T[39])(pipe, 0, dp, sizeof(par), &sbt, (unsigned)W, (unsigned)W, 1));
    t0 = now();
    CHECK(((launch)T[39])(pipe, 0, dp, sizeof(par), &sbt, (unsigned)W, (unsigned)W, 1));
    t0 = now() - t0;

    struct px
    {
        float a, b, c, d, e;
        unsigned id, z[2];
    } *im = malloc(W * W * 32);

    CHECK(cudaMemcpy(im, img, W * W * 32, 2));
    int bad = 0, hits = 0, edge = 0;
    for (i = 0; i < W * W; i++)
    {
        float X = (i % W + .5f) / W * 2 - 1, Y = (i / W + .5f) / W * 2 - 1, w[5], ax = X + .4f + .5f, ay = Y + .5f,
              bx = (X - .1f) / .8f + .5f, by = (Y - .2f) / .8f + .5f;
        int A = ax > 0 && ax < 1 && ay > 0 && ay < 1, B = bx > 0 && bx < 1 && by > 0 && by < 1;
        unsigned id;
#define NEAR(p) (fabsf(p) < 1e-4f || fabsf((p) - 1) < 1e-4f)
        if (NEAR(ax) || NEAR(ay) || NEAR(bx) || NEAR(by) || fabsf(ax - ay) < 1e-4f || fabsf(bx - by) < 1e-4f)
        {
            edge++;
            continue;
        }
        if (A || B)
        {
            float u = A ? ax : bx, t = A ? ay : by;
            int prim = t > u;
            hits++; /* triangle 0: corners 0 1 2; 1: corners 0 2 3 */
            w[0] = prim ? u : u - t;
            w[1] = prim ? t - u : t;
            w[2] = A ? 1 : 2;
            w[3] = A && B ? .25f : 1;
            id = (A ? 3 : 5) * 1000 + prim + 0xfe * 1000000u;
        }
        else
        {
            w[0] = (float)min((int)((X + 1) * 4), 7);
            w[1] = (float)min((int)((Y + 1) * 4), 7);
            w[2] = .5f;
            w[3] = -1;
            id = 77;
        }
        w[2] += 1;
        w[4] = (X + 1) / 2 * 3 + .5f;
        float *g_ = &im[i].a;
        int k, no = im[i].id != id && im[i].id != id + 1000000;
        for (k = 0; k < 5; k++) no |= !(fabsf(g_[k] - w[k]) < 1e-3f);
        if (no && bad++ < 6)
            printf("pixel %d %d: %g %g %g %g %g id %u, expected %g %g %g %g %g id %u\n", (int)(i % W), (int)(i / W), g_[0], g_[1],
                g_[2], g_[3], g_[4], im[i].id, w[0], w[1], w[2], w[3], w[4], id);
    }
    { /* launches in the background, as KeyShot uses them: launch, mark, other work while it runs, wait for the mark; the picture
         must stay the same */
        void *ev[2];
        float ms = 0;
        struct px *two = malloc(W * W * 32);
        int n;
        double a, sent = 0, work = 0, waited = 0, all = now();
        CHECK(cudaEventCreateWithFlags(&ev[0], 0));
        CHECK(cudaEventCreateWithFlags(&ev[1], 0));
        for (n = 0; n < 8; n++)
        {
            CHECK(cudaMemsetAsync(img, 0, W * W * 32, 0));
            CHECK(cudaEventRecord(ev[0], 0));
            a = now();
            CHECK(((launch)T[39])(pipe, 0, dp, sizeof(par), &sbt, (unsigned)W, (unsigned)W, 1));
            sent += now() - a;
            CHECK(cudaEventRecord(ev[1], 0));
            a = now();
            Sleep(30);
            work += now() - a;
            a = now();
            CHECK(cudaEventSynchronize(ev[1]));
            waited += now() - a;
            CHECK(cudaEventElapsedTime(&ms, ev[0], ev[1]));
            CHECK(cudaMemcpy(two, img, W * W * 32, 2));
            if (memcmp(two, im, W * W * 32))
            {
                printf("background launch %d: another picture\n", n);
                bad++;
            }
        }
        printf("8 background launches: %.0f ms in all, sending %.1f, other work %.1f, waiting %.1f each; the marks say %.1f ms\n",
            (now() - all) * 1000, sent * 125, work * 125, waited * 125, ms);
    }
    printf("%s: %d of %d pixels wrong, %d hits, %d on an edge not judged; launch %.1f ms\n", bad ? "FAILED" : "PASSED", bad,
        (int)(W * W), hits, edge, t0 * 1000);
    return bad != 0;
}
