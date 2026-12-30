/* Runs a capture (KSGPU_CAPTURE) again, without KeyShot and Wine.
 *   replay <libksgpu.dylib> <programs> <capture.ksc> <output folder>
 * REPEAT=<seconds> then repeats the 20th launch for that long and prints the GPU time once a second: only a steady load shows the
 * real speed. Addresses differ between runs, so every 8-byte word that points into captured memory is moved. */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <map>
#include <vector>
#include "../src/ksgpu.h"

struct range {
    uint64_t size, now;
    char *cpu;
};

static std::map<uint64_t, range> old;
static std::map<uint64_t, std::vector<char>> refs;
static ks_entry_fn entry;

static uint64_t moved(uint64_t a) {
    auto i = old.upper_bound(a);
    if (i == old.begin()) return a;
    --i;
    return a - i->first < i->second.size ? i->second.now + (a - i->first) : a;
}

static range *at(uint64_t a) {
    auto i = old.find(a);
    return i == old.end() ? nullptr : &i->second;
}

static char *cpuNow(uint64_t now) {
    for (auto &r : old)
        if (r.second.cpu && now - r.second.now < r.second.size) return r.second.cpu + (now - r.second.now);
    return nullptr;
}

static void picture(const char *path, const char *d, uint64_t w, uint64_t h, uint64_t bpp) {
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%llu %llu\n255\n", w, h);
    for (uint64_t y = 0; y < h; y++)
        for (uint64_t x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                float v;
                const char *p = d + (y * w + x) * bpp;
                if (bpp == 16)
                    v = ((const float *)p)[c];
                else if (bpp == 8)
                    v = (float)((const __fp16 *)p)[c];
                else
                    v = ((const uint8_t *)p)[c] / 255.f;
                fputc(v > 0 ? v < 1 ? (int)(v * 255 + .5f) : 255 : 0, f);
            }
    fclose(f);
}

int main(int argc, char **v) {
    @autoreleasepool {
        entry = (ks_entry_fn)dlsym(dlopen(v[1], RTLD_NOW), "ks_entry");
        FILE *f = fopen(v[3], "rb");
        char name[256];
        int launches = 0, bad = 0, pics = 0;
        uint64_t h[14];
        if (!entry || !f) {
            puts("no library or capture");
            return 1;
        }
        ks_req q = {};
        q.op = KS_INIT;
        q.p[0] = v[2];
        q.p[1] = name;
        if (entry(&q)) return 1;
        while (fread(h, sizeof h, 1, f) == 1) {
            if ((uint32_t)h[0] != 0x3143534b) {
                puts("damaged capture");
                return 1;
            }
            uint32_t op = (uint32_t)h[1];
            std::vector<char> a(h[12] + 8), b(h[13] + 8);
            if ((h[12] && fread(a.data(), h[12], 1, f) != 1) || (h[13] && fread(b.data(), h[13], 1, f) != 1)) {
                puts("capture ends early");
                break;
            }
            if (op == 100) {
                range *r = at(h[2]);
                if (!r) {
                    puts("memory unknown");
                    return 1;
                }
                uint64_t *w = (uint64_t *)a.data();
                for (uint64_t i = 0; i < h[12] / 8; i++)
                    if (w[i] > 0xffff) w[i] = moved(w[i]);
                memcpy(r->cpu, w, h[12]);
                for (auto &x : refs)
                    if (x.first - r->now < r->size) memcpy(r->cpu + (x.first - r->now), x.second.data(), x.second.size());
                continue;
            }
            if (op == 101) {
                range *r = at(h[2]);
                const float *x = (const float *)a.data(), *y = (const float *)r->cpu;
                uint64_t n = h[12] / 4, diff = 0, big = 0;
                for (uint64_t i = 0; i < n; i++)
                    if (memcmp(x + i, y + i, 4)) {
                        diff++;
                        if (!(fabsf(x[i] - y[i]) <= 1e-3f * fmaxf(1, fabsf(x[i])))) big++;
                    }
                printf("  after launch %d: memory of %llu bytes, %llu of %llu words differ, %llu by more than 0.1%%\n", launches,
                    h[12], diff, n, big);
                if (h[12] > 1 << 20) {
                    char p[600];
                    snprintf(p, 600, "%s/launch%02d-%llx-%llu.bin", v[4], launches, h[2], h[12]);
                    FILE *o = fopen(p, "wb");
                    fwrite(r->cpu, h[12], 1, o);
                    fclose(o);
                    snprintf(p, 600, "%s/launch%02d-%llx-%llu.keyshot.bin", v[4], launches, h[2], h[12]);
                    o = fopen(p, "wb");
                    fwrite(a.data(), h[12], 1, o);
                    fclose(o);
                }
                continue;
            }
            if (op == KS_PICTURE) {
                char p[600];
                snprintf(p, 600, "%s/keyshot-picture-%02d.ppm", v[4], launches);
                picture(p, a.data(), h[2], h[3], h[4]);
                pics++;
                continue;
            }
            q = {};
            q.op = op;
            memcpy(q.a, h + 2, sizeof q.a);
            char why[512] = "", copy[1];
            (void)copy;
            ks_copy c;
            ks_launch l;
            switch (op) {
            case KS_FREE:
            case KS_TEX_UNREF: q.a[0] = moved(q.a[0]); break;
            case KS_TEX_REF:
                q.p[0] = h[12] ? a.data() : NULL;
                if (!q.a[0]) q.a[4] = moved(q.a[4]);
                break;
            case KS_MODULE:
            case KS_PROGRAM: q.p[0] = a.data(); break;
            case KS_PIPELINE:
                q.p[0] = a.data();
                q.p[1] = why;
                break;
            case KS_MOVE:
                q.a[0] = moved(q.a[0]);
                q.a[1] = moved(q.a[1]);
                break;
            case KS_BUILD_TOP:
                q.a[0] = moved(q.a[0]);
                q.a[3] = moved(q.a[3]);
                break;
            case KS_BUILD: {
                ks_geom *g = (ks_geom *)a.data();
                for (uint64_t i = 0; i < q.a[0]; i++) {
                    g[i].vertices = moved(g[i].vertices);
                    if (g[i].indices) g[i].indices = moved(g[i].indices);
                }
                q.a[1] = moved(q.a[1]);
                q.p[0] = g;
                break;
            }
            case KS_TEX_COPY: {
                memcpy(&c, a.data(), sizeof c);
                uint64_t hh = c.h ? c.h : 1, d = c.d ? c.d : 1;
                c.mem = b.data();
                c.pitch = h[13] / hh / d;
                c.slice = c.pitch * hh;
                q.p[0] = &c;
                break;
            }
            case KS_LAUNCH:
                memcpy(&l, a.data(), sizeof l);
                l.params = moved(l.params);
                l.raygen = moved(l.raygen);
                l.miss = moved(l.miss);
                l.hitgroup = moved(l.hitgroup);
                l.callables = moved(l.callables);
                q.p[0] = &l;
                q.p[1] = why;
                break;
            }
            double t0 = CFAbsoluteTimeGetCurrent();
            int failed = entry(&q);
            double wall = (CFAbsoluteTimeGetCurrent() - t0) * 1000;
            if (failed) {
                printf("request %u failed: %s\n", op, why);
                bad++;
                continue;
            }
            if (op == KS_ALLOC)
                old[h[11]] = { h[2] < 16 ? 16 : h[2], q.r[0], (char *)q.r[1] };
            else if (op == KS_TEX_REF)
                old[h[11]] = { 8, q.r[0], NULL };
            else if (op == KS_FREE || op == KS_TEX_UNREF) {
                uint64_t n = q.a[0];
                range r = old[h[2]];
                old.erase(h[2]);
                for (auto i = refs.begin(); i != refs.end();) i = i->first - n < r.size ? refs.erase(i) : std::next(i);
            } else if (op == KS_BUILD || op == KS_BUILD_TOP || op == KS_MOVE) {
                char *p = cpuNow(q.r[0]);
                if (p) refs[q.r[0]] = std::vector<char>(p, p + 24);
            } else if ((op == KS_TEX_NEW || op == KS_MODULE || op == KS_PROGRAM || op == KS_PIPELINE) && q.r[0] != h[11]) {
                printf("request %u: number %llu, was %llu\n", op, q.r[0], h[11]);
                bad++;
            } else if (op == KS_LAUNCH && launches == 19 && getenv("REPEAT")) {
                double t0 = CFAbsoluteTimeGetCurrent(), end = atof(getenv("REPEAT")), sum = 0;
                int n = 0, sec = 0;
                printf("steady:");
                while (CFAbsoluteTimeGetCurrent() - t0 < end) {
                    entry(&q);
                    sum += q.r[0] / 1000.0;
                    n++;
                    if (CFAbsoluteTimeGetCurrent() - t0 >= sec + 1) {
                        printf(" %.1f", sum / n);
                        sum = n = 0;
                        sec++;
                    }
                }
                printf("\n");
                return 0;
            } else if (op == KS_LAUNCH) {
                launches++;
                printf("launch %d: %u x %u, %.1f ms on the GPU, %.1f ms in all\n", launches, l.width, l.height, q.r[0] / 1000.0,
                    wall);
            }
        }
        printf("%d launches, %d pictures, %d problems\n", launches, pics, bad);
        return bad != 0;
    }
}
