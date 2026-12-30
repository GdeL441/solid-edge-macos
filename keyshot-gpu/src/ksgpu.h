/* Between the Windows side (ksgpu_pe.c: what KeyShot calls) and the macOS side (ksgpu_mac.m: Metal). One function carries every
 * request, struct ks_req goes in and comes back. Device addresses are Metal's own GPU addresses. */
#ifndef KSGPU_H
#define KSGPU_H
#include <stdint.h>

enum ks_op
{
    KS_INIT, /* p0 folder of the translated programs (macOS path), p1 char[256] for the GPU's name, a0 log, a1 capture -> r0
                usable memory */
    KS_ALLOC, /* a0 bytes -> r0 GPU address, r1 the same memory for the CPU */
    KS_FREE, /* a0 GPU address */
    KS_USED, /* -> r0 bytes allocated */
    KS_TEX_NEW, /* a0 width, a1 height (0: 1D), a2 depth (0: not 3D), a3 levels, a4 enum ks_fmt -> r0 texture */
    KS_TEX_FREE, /* a0 texture */
    KS_TEX_COPY, /* p0 struct ks_copy */
    KS_TEX_REF, /* a0 texture (0: linear memory at a4), a1 address modes (4 bits each), a2 flags, a3 fmt, a4 address, a5 width,
                   a6 height, a7 pitch, a8 levels start, p0 float[2] lod clamp -> r0 GPU address of the texture reference */
    KS_TEX_UNREF, /* a0 */
    KS_MODULE, /* p0 PTX text, a0 length -> r0 module number, 0 if it is not among the translated ones */
    KS_PROGRAM, /* a0 module, p0 name -> r0 program number, 0 if unknown */
    KS_PIPELINE, /* p0 uint32_t program numbers, a0 count, a1 call depth -> r0 pipeline; p1 char[512] error text */
    KS_PIPELINE_FREE,
    KS_BUILD, /* p0 struct ks_geom[a0], a1 output address -> r0 handle */
    KS_BUILD_TOP, /* a0 address of OptixInstance[], a1 count, a2 stride, a3 output address -> r0 handle */
    KS_MOVE, /* a0 handle, a1 output address -> r0 handle */
    KS_LAUNCH, /* p0 struct ks_launch, a0 1: come back while it still runs (then r1 has KS_RUNNING, and KS_WAIT gives the rest) ->
                  r0 microseconds on the GPU; p1 char[512] error text */
    KS_PICTURE, /* p0 the picture handed to OpenGL, a0 width, a1 height, a2 bytes per pixel: only for the capture */
    /* numbers are in saved captures: add new ones at the end */
    KS_COPY, /* a0 to, a1 from, a2 bytes: ordinary addresses, several cores at once */
    KS_DENOISE_OPEN, /* p1 char[512] for what it is, or why not */
    KS_DENOISE, /* p0 struct ks_denoise, p1 char[512] for errors -> r0 microseconds on the GPU */
    KS_WAIT, /* the end of the launch that still runs -> r0 microseconds on the GPU, p1 char[512] error text */
    KS_OPS
};

enum ks_fmt
{
    KS_F_NONE,
    KS_R8,
    KS_RG8,
    KS_RGBA8,
    KS_R16,
    KS_RG16,
    KS_RGBA16,
    KS_R16F,
    KS_RG16F,
    KS_RGBA16F,
    KS_R32F,
    KS_RG32F,
    KS_RGBA32F,
    KS_R32I,
    KS_RG32I,
    KS_RGBA32I,
    KS_R8I,
    KS_RGBA8I,
    KS_R16I,
    KS_FMTS
};

enum
{
    KS_TEX_LINEAR = 1,
    KS_TEX_TEXELS = 2,
    KS_TEX_MIP_LINEAR = 4,
    KS_TEX_SRGB = 8
};

#define KS_RUNNING (1ull << 63)

struct ks_req
{
    uint32_t op, ok;
    uint64_t a[9], r[2];
    void *p[2];
};

struct ks_copy
{
    uint64_t tex;
    void *mem;
    uint64_t pitch, slice;
    uint32_t level, to_tex, x, y, z, w, h, d;
};

struct ks_geom
{
    uint32_t boxes, count; /* boxes: bounding boxes, else triangles */
    uint64_t vertices, vertex_stride, vertex_count, indices, index_stride;
    uint32_t index16, pad;
};

/* mem 0 = not there */
struct ks_pic
{
    char *mem;
    uint64_t row, pixel;
};

/* alpha_kept: the 4th value of the result is not touched; state: progress in thousandths, cancel */
struct ks_denoise
{
    struct ks_pic in, albedo, normal, out;
    uint32_t w, h, quality, alpha_kept;
    float blend;
    uint32_t clean;
    volatile int32_t *state;
};

struct ks_launch
{
    uint64_t pipeline, params, params_size, raygen, miss, hitgroup, callables;
    uint32_t miss_stride, hit_stride, call_stride, width, height, hits;
};

typedef int32_t (*ks_entry_fn)(struct ks_req *);
#endif
