// macOS side of the pretend NVIDIA card: memory, textures, ray tracing scenes and launches on Metal.
// clang -arch x86_64 -O2 -fobjc-arc -dynamiclib ksgpu_mac.m -framework Foundation -framework Metal -o libksgpu.dylib
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <simd/simd.h>
#include "ksgpu.h"
#include "denoise.h"
#include <spawn.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <poll.h>

// the same as in runtime.h.metal
typedef struct {
    MTLResourceID as;
    uint64_t instances;
    uint32_t custom, pad;
} AsRef;

typedef struct {
    float toWorld[12], toObject[12];
    uint32_t sbtOffset, id;
    uint64_t pad;
} Inst;

typedef struct {
    uint64_t scene, globals, stack, hitgroup, miss, callables, raygen;
    uint32_t hitStride, missStride, callStride, stackBytes;
    uint32_t dim[2], from, to;
} Launch;

typedef struct {
    MTLResourceID tex, smp;
    uint32_t flags, w, h, d;
} TexRef;

_Static_assert(sizeof(AsRef) == 24 && sizeof(Inst) == 112 && sizeof(TexRef) == 32 && sizeof(Launch) == 88,
    "layouts differ from the Metal side");

// what KeyShot fills in (OptixInstance)
typedef struct {
    float transform[12];
    uint32_t id, sbtOffset, mask, flags;
    uint64_t handle;
    uint32_t pad[2];
} OptixInst;

@interface KsMem : NSObject {
  @public
    id<MTLBuffer> buf;
    uint64_t gpu;
    NSMutableDictionary<NSNumber *, NSArray *> *accels;
}
@end
@implementation KsMem
@end
@interface KsPipe : NSObject {
  @public
    id<MTLComputePipelineState> state;
    id<MTLVisibleFunctionTable> table;
}
@end
@implementation KsPipe
@end
@interface KsProg : NSObject {
  @public
    NSString *module, *name;
}
@end
@implementation KsProg
@end

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLResidencySet> live;
static NSObject *lock;
static NSMutableArray<KsMem *> *mems;  // sorted by address
static NSMutableDictionary<NSNumber *, id> *objects;  // textures, samplers, pipelines by number
static NSMutableDictionary<NSString *, id<MTLLibrary>> *libs;
static NSMutableDictionary<NSString *, NSString *> *byHash;
static NSMutableArray *mods;
static NSMutableArray<KsProg *> *progs;
static NSMutableDictionary<NSNumber *, id> *refs;
static NSString *folder;
static uint64_t next = 1;
static id<MTLBuffer> globals, stack, copies;
static uint64_t used;
static bool dirty;
static int logging;
static id<MTLAccelerationStructure> emptyBlas;
static id<MTLEvent> order;
static uint64_t turn;
#define LOG(...)                                    \
    do {                                            \
        if (logging) {                              \
            fprintf(stderr, "ksgpu: " __VA_ARGS__); \
            fputc('\n', stderr);                    \
        }                                           \
    } while (0)
#define FAIL(...)                               \
    do {                                        \
        fprintf(stderr, "ksgpu: " __VA_ARGS__); \
        fputc('\n', stderr);                    \
        return 1;                               \
    } while (0)

static NSCountedSet *held;  // a compacted or shared structure has several owners

static void keep(id<MTLAllocation> a) {
    if (!held) held = [NSCountedSet new];
    [held addObject:a];
    if ([held countForObject:a] == 1) {
        [live addAllocation:a];
        dirty = true;
    }
}

static void drop(id<MTLAllocation> a) {
    if (![held countForObject:a]) return;
    [held removeObject:a];
    if (![held countForObject:a]) {
        [live removeAllocation:a];
        dirty = true;
    }
}

static NSUInteger place(uint64_t gpu) {  // index of the first block after gpu
    NSUInteger lo = 0, hi = mems.count;
    while (lo < hi) {
        NSUInteger m = (lo + hi) / 2;
        if (mems[m]->gpu <= gpu)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

static KsMem *find(uint64_t gpu, uint64_t *off) {
    NSUInteger i = place(gpu);
    if (!i) return nil;
    KsMem *m = mems[i - 1];
    if (gpu - m->gpu >= m->buf.length) return nil;
    if (off) *off = gpu - m->gpu;
    return m;
}

static void *cpu(uint64_t gpu) {
    uint64_t o;
    KsMem *m = find(gpu, &o);
    return m ? (char *)m->buf.contents + o : NULL;
}

static MTLPixelFormat format(uint32_t f) {
    static const MTLPixelFormat t[KS_FMTS] = { 0, MTLPixelFormatR8Unorm, MTLPixelFormatRG8Unorm, MTLPixelFormatRGBA8Unorm,
        MTLPixelFormatR16Unorm, MTLPixelFormatRG16Unorm, MTLPixelFormatRGBA16Unorm, MTLPixelFormatR16Float,
        MTLPixelFormatRG16Float, MTLPixelFormatRGBA16Float, MTLPixelFormatR32Float, MTLPixelFormatRG32Float,
        MTLPixelFormatRGBA32Float, MTLPixelFormatR32Sint, MTLPixelFormatRG32Sint, MTLPixelFormatRGBA32Sint, MTLPixelFormatR8Sint,
        MTLPixelFormatRGBA8Sint, MTLPixelFormatR16Sint };
    return f < KS_FMTS ? t[f] : 0;
}

static id<MTLCommandBuffer> finish(id<MTLCommandBuffer> cb, char *err) {
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.status == MTLCommandBufferStatusError) {
        fprintf(stderr, "ksgpu: GPU error: %s\n", cb.error.localizedDescription.UTF8String);
        if (err) strlcpy(err, cb.error.localizedDescription.UTF8String, 512);
        return nil;
    }
    return cb;
}

static void residency(void) {
    if (dirty) {
        [live commit];
        [live requestResidency];
        dirty = false;
    }
}

static id<MTLAccelerationStructure> build(MTLAccelerationStructureDescriptor *d) {
    MTLAccelerationStructureSizes s = [dev accelerationStructureSizesWithDescriptor:d];
    id<MTLAccelerationStructure> a = [dev newAccelerationStructureWithSize:s.accelerationStructureSize];
    id<MTLBuffer> scratch = [dev newBufferWithLength:MAX(s.buildScratchBufferSize, 16) options:MTLResourceStorageModePrivate];
    if (!a || !scratch) return nil;
    residency();
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    id<MTLAccelerationStructureCommandEncoder> e = [cb accelerationStructureCommandEncoder];
    [e buildAccelerationStructure:a descriptor:d scratchBuffer:scratch scratchBufferOffset:0];
    [e endEncoding];
    return finish(cb, NULL) ? a : nil;
}

// A handle is the address of an AsRef, written where KeyShot wanted the structure. What belongs to it lives as long as that
// memory.
static uint64_t publish(uint64_t at, id<MTLAccelerationStructure> a, AsRef r, NSArray *keepAlso) {
    uint64_t o;
    KsMem *m = find(at, &o);
    if (!m || o + sizeof r > m->buf.length) return 0;
    if (!m->accels) m->accels = [NSMutableDictionary new];
    NSArray *old = m->accels[@(o)];
    m->accels[@(o)] = [@[ a, @(r.custom) ] arrayByAddingObjectsFromArray:keepAlso ?: @[]];
    memcpy((char *)m->buf.contents + o, &r, sizeof r);
    keep(a);
    for (id x in keepAlso)
        if ([x conformsToProtocol:@protocol(MTLAllocation)]) keep(x);
    for (id x in old)
        if ([x conformsToProtocol:@protocol(MTLAllocation)]) drop(x);
    return at;
}

static NSArray *owned(uint64_t handle) {
    uint64_t o;
    KsMem *m = find(handle, &o);
    return m ? m->accels[@(o)] : nil;
}

static void invert(const float *m, float *o) {
    simd_float4x4 a = { { { m[0], m[4], m[8], 0 }, { m[1], m[5], m[9], 0 }, { m[2], m[6], m[10], 0 },
        { m[3], m[7], m[11], 1 } } };
    a = simd_inverse(a);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) o[r * 4 + c] = a.columns[c][r];
}

static int build_top(struct ks_req *q) {
    uint64_t n = q->a[1], stride = q->a[2] ?: sizeof(OptixInst);
    const char *src = n ? cpu(q->a[0]) : "";
    if (!src) FAIL("instances are not in device memory");
    id<MTLBuffer> rec = [dev newBufferWithLength:MAX(n, 1) * sizeof(Inst) options:0],
                  ds = [dev newBufferWithLength:MAX(n, 1) * sizeof(MTLAccelerationStructureUserIDInstanceDescriptor) options:0];
    Inst *R = rec.contents;
    MTLAccelerationStructureUserIDInstanceDescriptor *D = ds.contents;
    NSMutableArray *subs = [NSMutableArray new];
    NSMapTable *seen = [NSMapTable strongToStrongObjectsMapTable];
    uint32_t custom = 0, missing = 0;
    for (uint64_t i = 0; i < n; i++) {
        const OptixInst *s = (const void *)(src + i * stride);
        NSArray *a = s->handle ? owned(s->handle) : nil;
        uint32_t mask = s->mask & 255;
        if (!a) {
            missing++;
            mask = 0;
            a = @[ emptyBlas, @0 ];
        }
        NSNumber *at = [seen objectForKey:a[0]];
        if (!at) {
            at = @(subs.count);
            [seen setObject:at forKey:a[0]];
            [subs addObject:a[0]];
        }
        if ([a[1] intValue]) custom = 1;
        memcpy(R[i].toWorld, s->transform, 48);
        invert(s->transform, R[i].toObject);
        R[i].sbtOffset = s->sbtOffset;
        R[i].id = s->id;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) D[i].transformationMatrix.columns[c].elements[r] = s->transform[r * 4 + c];
        D[i].options = MTLAccelerationStructureInstanceOptionOpaque |
                       ((s->flags & 1) ? MTLAccelerationStructureInstanceOptionDisableTriangleCulling : 0) |
                       ((s->flags & 2) ? 0 : MTLAccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise);
        D[i].mask = mask;
        D[i].intersectionFunctionTableOffset = 0;
        D[i].accelerationStructureIndex = at.unsignedIntValue;
        D[i].userID = s->id;
    }
    if (missing) fprintf(stderr, "ksgpu: %u of %llu instances have no geometry\n", missing, n);
    MTLInstanceAccelerationStructureDescriptor *d = [MTLInstanceAccelerationStructureDescriptor descriptor];
    d.instancedAccelerationStructures = subs;
    d.instanceCount = n;
    d.instanceDescriptorBuffer = ds;
    d.instanceDescriptorStride = sizeof *D;
    d.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeUserID;
    id<MTLAccelerationStructure> a = build(d);
    if (!a) FAIL("could not build the scene");
    AsRef r = { a.gpuResourceID, rec.gpuAddress, custom, 0 };
    q->r[0] = publish(q->a[3], a, r, [subs arrayByAddingObject:rec]);
    LOG("scene of %llu instances, %lu shapes, curves %u", n, subs.count, custom);
    return q->r[0] == 0;
}

static int build_shape(struct ks_req *q) {
    const struct ks_geom *g = q->p[0];
    NSMutableArray *gs = [NSMutableArray new];
    uint32_t custom = 0;
    for (uint64_t i = 0; i < q->a[0]; i++, g++) {
        uint64_t vo = 0, io = 0;
        KsMem *v = find(g->vertices, &vo), *x = g->indices ? find(g->indices, &io) : nil;
        if (!v || (g->indices && !x)) FAIL("geometry is not in device memory");
        if (g->boxes) {
            MTLAccelerationStructureBoundingBoxGeometryDescriptor *d =
                [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
            custom = 1;
            d.boundingBoxBuffer = v->buf;
            d.boundingBoxBufferOffset = vo;
            d.boundingBoxStride = g->vertex_stride;
            d.boundingBoxCount = g->count;
            d.opaque = YES;
            [gs addObject:d];
        } else {
            MTLAccelerationStructureTriangleGeometryDescriptor *d =
                [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            id<MTLBuffer> ib = x ? x->buf : nil;
            uint64_t tight = g->index16 ? 6 : 12;
            if (ib && g->index_stride && g->index_stride != tight) {  // Metal wants the indices next to each other
                id<MTLBuffer> t = [dev newBufferWithLength:MAX(g->count, 1) * tight options:0];
                const char *s = (const char *)ib.contents + io;
                for (uint32_t k = 0; k < g->count; k++) memcpy((char *)t.contents + k * tight, s + k * g->index_stride, tight);
                ib = t;
                io = 0;
                keep(t);
                [gs addObject:t];
            }
            d.vertexBuffer = v->buf;
            d.vertexBufferOffset = vo;
            d.vertexStride = g->vertex_stride;
            d.vertexFormat = MTLAttributeFormatFloat3;
            d.triangleCount = g->count;
            d.opaque = YES;
            if (ib) {
                d.indexBuffer = ib;
                d.indexBufferOffset = io;
                d.indexType = g->index16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
            }
            [gs addObject:d];
        }
    }
    NSMutableArray *temp = [NSMutableArray new];
    for (id x in gs)
        if ([x conformsToProtocol:@protocol(MTLBuffer)]) [temp addObject:x];
    [gs removeObjectsInArray:temp];
    MTLPrimitiveAccelerationStructureDescriptor *d = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
    d.geometryDescriptors = gs;
    id<MTLAccelerationStructure> a = build(d);
    for (id x in temp) drop(x);
    if (!a) FAIL("could not build a shape");
    AsRef r = { a.gpuResourceID, 0, custom, 0 };
    q->r[0] = publish(q->a[1], a, r, nil);
    return q->r[0] == 0;
}

static id<MTLLibrary> library(NSString *name, char *err) {
    id<MTLLibrary> l = libs[name];
    if (l) return l;
    NSString *src = [NSString stringWithContentsOfFile:[folder stringByAppendingFormat:@"/%@.metal", name]
                                              encoding:NSUTF8StringEncoding
                                                 error:nil];
    MTLCompileOptions *o = [MTLCompileOptions new];
    o.languageVersion = MTLLanguageVersion3_1;
    o.mathMode = MTLMathModeSafe;
    NSError *e = nil;
    if (!src || !(l = [dev newLibraryWithSource:src options:o error:&e])) {
        fprintf(stderr, "ksgpu: %s: %s\n", name.UTF8String, src ? e.localizedDescription.UTF8String : "missing");
        if (err) strlcpy(err, src ? e.localizedDescription.UTF8String : "missing", 512);
        return nil;
    }
    return libs[name] = l;
}

static int pipeline(struct ks_req *q) {
    const uint32_t *p = q->p[0];
    char *err = q->p[1];
    NSMutableArray *fns = [NSMutableArray new];
    NSMutableIndexSet *set = [NSMutableIndexSet new];
    double t = CFAbsoluteTimeGetCurrent();
    for (uint64_t i = 0; i < q->a[0]; i++)
        if (p[i]) [set addIndex:p[i]];
    NSMutableArray *names = [NSMutableArray new];
    [set enumerateIndexesUsingBlock:^(NSUInteger i, BOOL *s) {
        (void)s;
        if (![names containsObject:progs[i]->module]) [names addObject:progs[i]->module];
    }];
    NSMutableDictionary *made = [NSMutableDictionary new];  // the compiler works on several at once
    dispatch_apply(names.count, DISPATCH_APPLY_AUTO, ^(size_t i) {
        @autoreleasepool {
            NSString *n = names[i];
            if (libs[n]) return;
            NSString *src = [NSString stringWithContentsOfFile:[folder stringByAppendingFormat:@"/%@.metal", n]
                                                      encoding:NSUTF8StringEncoding
                                                         error:nil];
            if (!src) return;
            MTLCompileOptions *o = [MTLCompileOptions new];
            o.languageVersion = MTLLanguageVersion3_1;
            o.mathMode = MTLMathModeSafe;
            id<MTLLibrary> l = [dev newLibraryWithSource:src options:o error:nil];
            if (l) @synchronized(made) {
                    made[n] = l;
                }
        }
    });
    [libs addEntriesFromDictionary:made];
    __block bool bad = false;
    [set enumerateIndexesUsingBlock:^(NSUInteger i, BOOL *s) {
        id<MTLFunction> f = [library(progs[i]->module, err) newFunctionWithName:progs[i]->name];
        if (f)
            [fns addObject:f];
        else {
            bad = true;
            *s = YES;
        }
    }];
    if (bad) FAIL("pipeline: a program is missing");
    MTLComputePipelineDescriptor *d = [MTLComputePipelineDescriptor new];
    d.computeFunction = [library(@"launch", err) newFunctionWithName:@"rt_launch"];
    if (!d.computeFunction) return 1;
    MTLLinkedFunctions *lf = [MTLLinkedFunctions new];
    lf.functions = fns;
    d.linkedFunctions = lf;
    d.maxCallStackDepth = MAX(q->a[1], 1);
    NSError *e = nil;
    KsPipe *k = [KsPipe new];
    k->state = [dev newComputePipelineStateWithDescriptor:d options:0 reflection:nil error:&e];
    if (!k->state) {
        if (err) strlcpy(err, e.localizedDescription.UTF8String, 512);
        FAIL("pipeline: %s", e.localizedDescription.UTF8String);
    }
    MTLVisibleFunctionTableDescriptor *vd = [MTLVisibleFunctionTableDescriptor new];
    vd.functionCount = progs.count;
    k->table = [k->state newVisibleFunctionTableWithDescriptor:vd];
    __block NSUInteger at = 0;
    [set enumerateIndexesUsingBlock:^(NSUInteger i, BOOL *s) {
        (void)s;
        [k->table setFunction:[k->state functionHandleWithFunction:fns[at++]] atIndex:i];
    }];
    keep(k->table);
    objects[@(next)] = k;
    q->r[0] = next++;
    LOG("pipeline of %lu programs in %.1f s", fns.count, CFAbsoluteTimeGetCurrent() - t);
    return 0;
}

static FILE *cap;
static bool lost;

enum { PARTS = 64 };  // the launch that runs: every request but memory for something new waits for its end first

static id<MTLCommandBuffer> running[PARTS];
static uint32_t nrunning;
static double last;

static int launch_end(double *us, char *why) {
    double gpu = 0;
    bool bad = false;
    if (!nrunning) return 0;
    for (uint32_t i = 0; i < nrunning; i++) {
        id<MTLCommandBuffer> c = running[i];
        [c waitUntilCompleted];
        if (c.status == MTLCommandBufferStatusError) {
            bad = true;
            fprintf(stderr, "ksgpu: GPU error: %s\n", c.error.localizedDescription.UTF8String);
            if (why) strlcpy(why, c.error.localizedDescription.UTF8String, 512);
        }
        gpu += c.GPUEndTime - c.GPUStartTime;
        running[i] = nil;
    }
    nrunning = 0;
    if (us) *us = gpu * 1e6;
    if (bad) {
        lost = true;
        return 1;
    }
    last = gpu;
    return 0;
}

static int launch(struct ks_req *q) {
    CFAbsoluteTime began = CFAbsoluteTimeGetCurrent();
    const struct ks_launch *l = q->p[0];
    KsPipe *k = objects[@(l->pipeline)];
    const void *params = cpu(l->params);
    if (!k || !params) FAIL("launch: no pipeline or parameters");

    // The threads of a launch. On an M4 Pro 4096 is the fastest under steady load: with fewer the GPU has idle time, and with
    // more it slows down after some seconds, which a short test does not show.
    enum { THREADS = 4096, STACK_BYTES = 32768 };

    static id<MTLBuffer> nextBlock;  // per part: the next block of the picture to draw
    if (!nextBlock) {
        nextBlock = [dev newBufferWithLength:PARTS * 4 options:0];
        keep(nextBlock);
    }
    if (!stack) {
        stack = [dev newBufferWithLength:(uint64_t)STACK_BYTES * THREADS options:MTLResourceStorageModePrivate];
        if (!stack) FAIL("no memory for the stacks");
        keep(stack);
    }
    if (copies.length < l->params_size) {
        if (copies) drop(copies);
        copies = [dev newBufferWithLength:MAX(l->params_size, 4096) options:0];
        keep(copies);
    }
    memcpy(copies.contents, params, l->params_size);
    memset(nextBlock.contents, 0, PARTS * 4);
    residency();
    // Long launches go in parts of about 0.15 s, so that macOS stays responsive.
    uint32_t blockHeight = MAX(k->state.threadExecutionWidth / 8, 1), rows = (l->height + blockHeight - 1) / blockHeight;
    uint32_t parts = MIN(MIN((uint32_t)(last / 0.15) + 1, PARTS), rows);
    Launch L = { copies.gpuAddress, globals.gpuAddress, stack.gpuAddress, l->hitgroup, l->miss, l->callables, l->raygen,
        l->hit_stride, l->miss_stride, l->call_stride, STACK_BYTES, { l->width, l->height }, 0, 0 };
    id<MTLCommandBuffer> cb[PARTS];
    for (uint32_t i = 0; i < parts; i++) {
        cb[i] = [queue commandBufferWithUnretainedReferences];
        if (i) [cb[i] encodeWaitForEvent:order value:turn];  // the parts share the stacks
        id<MTLComputeCommandEncoder> e = [cb[i] computeCommandEncoder];
        L.from = rows * i / parts;
        L.to = rows * (i + 1) / parts;
        [e setComputePipelineState:k->state];
        [e setVisibleFunctionTable:k->table atBufferIndex:1];
        [e setBytes:&L length:sizeof L atIndex:0];
        [e setBuffer:nextBlock offset:i * 4 atIndex:2];
        [e dispatchThreads:MTLSizeMake(THREADS, 1, 1) threadsPerThreadgroup:MTLSizeMake(k->state.threadExecutionWidth, 1, 1)];
        [e endEncoding];
        [cb[i] encodeSignalEvent:order value:++turn];
        [cb[i] commit];
    }
    q->r[1] = (uint64_t)((CFAbsoluteTimeGetCurrent() - began) * 1e6) | (uint64_t)parts << 32;
    for (uint32_t i = 0; i < parts; i++) running[i] = cb[i];
    nrunning = parts;
    if (q->a[0] && !cap) {
        q->r[1] |= KS_RUNNING;
        return 0;
    }
    double us = 0;
    int e = launch_end(&us, q->p[1]);
    q->r[0] = (uint64_t)us;
    return e;
}

static int tex_ref(struct ks_req *q) {
    id<MTLTexture> t;
    uint64_t off;
    uint32_t flags = (uint32_t)q->a[2];
    if (q->a[0]) {
        t = objects[@(q->a[0])];
        MTLPixelFormat f = format((uint32_t)q->a[3]);
        if (t && f && f != t.pixelFormat) {
            t = [t newTextureViewWithPixelFormat:f];
        }
    } else {
        KsMem *m = find(q->a[4], &off);
        if (!m) FAIL("texture is not in device memory");
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format((uint32_t)q->a[3])
                                                                                     width:q->a[5]
                                                                                    height:MAX(q->a[6], 1)
                                                                                 mipmapped:NO];
        d.storageMode = m->buf.storageMode;
        if (!q->a[6]) d.textureType = MTLTextureTypeTextureBuffer;
        t = [m->buf newTextureWithDescriptor:d offset:off bytesPerRow:q->a[7]];
    }
    if (!t) FAIL("no texture");
    MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
    MTLSamplerAddressMode mode[4] = { MTLSamplerAddressModeRepeat, MTLSamplerAddressModeClampToEdge,
        MTLSamplerAddressModeMirrorRepeat, MTLSamplerAddressModeClampToBorderColor };
    s.sAddressMode = mode[q->a[1] & 3];
    s.tAddressMode = mode[q->a[1] >> 4 & 3];
    s.rAddressMode = mode[q->a[1] >> 8 & 3];
    s.supportArgumentBuffers = YES;
    s.minFilter = s.magFilter = (flags & KS_TEX_LINEAR) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    s.mipFilter = t.mipmapLevelCount > 1 ? ((flags & KS_TEX_MIP_LINEAR) ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest)
                                         : MTLSamplerMipFilterNotMipmapped;
    if (q->p[0] && t.mipmapLevelCount > 1) {
        const float *c = q->p[0];
        s.lodMinClamp = c[0];
        s.lodMaxClamp = MAX(c[1], c[0]);
    }
    id<MTLSamplerState> ss = [dev newSamplerStateWithDescriptor:s];
    id<MTLBuffer> b = [dev newBufferWithLength:sizeof(TexRef) options:0];
    if (!ss || !b) FAIL("no sampler");
    *(TexRef *)b.contents = (TexRef){ t.gpuResourceID, ss.gpuResourceID, (flags & KS_TEX_TEXELS) ? 1 : 0, (uint32_t)t.width,
        (uint32_t)t.height, (uint32_t)t.depth };
    keep(b);
    bool own = !q->a[0] || t != objects[@(q->a[0])];
    if (own) keep(t);
    refs[@(b.gpuAddress)] = @[ b, ss, t, @(own) ];
    q->r[0] = b.gpuAddress;
    return 0;
}

static int tex_copy(const struct ks_copy *c) {
    id<MTLTexture> t = objects[@(c->tex)];
    if (!t) FAIL("copy: no such texture");
    MTLRegion r = { { c->x, c->y, c->z }, { c->w, MAX(c->h, 1), MAX(c->d, 1) } };
    bool one = t.textureType == MTLTextureType1D, three = t.textureType == MTLTextureType3D;
    if (c->to_tex)
        [t replaceRegion:r
              mipmapLevel:c->level
                    slice:0
                withBytes:c->mem
              bytesPerRow:one ? 0 : c->pitch
            bytesPerImage:three ? c->slice : 0];
    else
        [t getBytes:c->mem
              bytesPerRow:one ? 0 : c->pitch
            bytesPerImage:three ? c->slice : 0
               fromRegion:r
              mipmapLevel:c->level
                    slice:0];
    return 0;
}

static int open_gpu(struct ks_req *q) {
    // Residency sets, which make scenes with thousands of buffers fast enough, exist since macOS 15. prepare.sh checks this too,
    // but a prefix can move to another Mac. Metal is linked weakly (build.sh), so that this runs at all on an older macOS.
    if (![NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:(NSOperatingSystemVersion){ 15, 0, 0 }]) {
        FAIL("needs macOS 15 or newer, this is %s. KeyShot renders on the CPU.",
            NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String);
    }
    if (!(dev = MTLCreateSystemDefaultDevice()) || !dev.supportsRaytracing || !dev.supportsFunctionPointers) {
        dev = nil;
        FAIL("this GPU has no ray tracing for Metal. KeyShot renders on the CPU.");
    }
    logging = (int)q->a[0];
    folder = @((const char *)q->p[0]);
    queue = [dev newCommandQueue];
    order = [dev newEvent];
    mems = [NSMutableArray new];
    objects = [NSMutableDictionary new];
    libs = [NSMutableDictionary new];
    refs = [NSMutableDictionary new];
    byHash = [NSMutableDictionary new];
    mods = [@[ @"" ] mutableCopy];
    progs = [@[ [KsProg new] ] mutableCopy];
    MTLResidencySetDescriptor *rd = [MTLResidencySetDescriptor new];
    live = [dev newResidencySetWithDescriptor:rd error:nil];
    [queue addResidencySet:live];
    NSData *g = [NSData dataWithContentsOfFile:[folder stringByAppendingPathComponent:@"globals.bin"]];
    NSString *m = [NSString stringWithContentsOfFile:[folder stringByAppendingPathComponent:@"modules.txt"]
                                            encoding:NSUTF8StringEncoding
                                               error:nil];
    if (!g || !m) {
        dev = nil;
        FAIL("no translated programs in %s", folder.UTF8String);
    }
    globals = [dev newBufferWithBytes:g.bytes length:MAX(g.length, 16) options:0];
    keep(globals);
    for (NSString *s in [m componentsSeparatedByString:@"\n"]) {
        NSArray *p = [s componentsSeparatedByString:@" "];
        if (p.count == 2) byHash[p[0]] = p[1];
    }
    {
        float v[9] = { 0 };
        id<MTLBuffer> b = [dev newBufferWithBytes:v length:sizeof v options:0];
        MTLAccelerationStructureTriangleGeometryDescriptor *d = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        d.vertexBuffer = b;
        d.vertexStride = 12;
        d.triangleCount = 1;
        keep(b);
        MTLPrimitiveAccelerationStructureDescriptor *p = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        p.geometryDescriptors = @[ d ];
        emptyBlas = build(p);
        drop(b);
        keep(emptyBlas);
    }
    return 0;
}

static int start(struct ks_req *q) {
    if (!dev && open_gpu(q)) return 1;
    if (q->p[1]) strlcpy(q->p[1], dev.name.UTF8String, 256);
    q->r[0] = dev.recommendedMaxWorkingSetSize;
    return 0;
}

// ---- capture: every request up to the 20th launch, with the memory it reads, for tools/replay.m. Off unless KSGPU_CAPTURE is
// set: launches with fewer hit records than that are left out. One capture in all: none is made while out/capture has one.
enum { CAP_MEM = 100, CAP_AFTER = 101, CAP_LAUNCHES = 20 };

static FILE *cap;
static uint32_t capHits;
static uint64_t capSize;
static int capLaunches;
static NSMapTable *capSeen;

static void capEnd(const char *why) {
    if (!cap) return;
    fclose(cap);
    cap = NULL;
    capSeen = nil;
    fprintf(stderr, "ksgpu: capture %s: %d launches, %llu MB\n", why, capLaunches, capSize >> 20);
}

static void capPut(uint32_t op, const struct ks_req *q, const void *a, uint64_t na, const void *b, uint64_t nb) {
    if (!cap) return;
    if (capSize + na + nb > 4000000000ull) {
        capEnd("stopped at its size limit");
        return;
    }
    uint64_t h[14] = { 0x3143534b, op };
    if (q) {
        memcpy(h + 2, q->a, sizeof q->a);
        memcpy(h + 11, q->r, 8);
    }
    h[12] = na;
    h[13] = nb;
    if (fwrite(h, sizeof h, 1, cap) != 1 || (na && fwrite(a, na, 1, cap) != 1) || (nb && fwrite(b, nb, 1, cap) != 1)) {
        capEnd("could not be written");
        return;
    }
    capSize += sizeof h + na + nb;
}

static uint64_t sum(const void *p, uint64_t n) {
    const uint64_t *w = p;
    uint64_t a = n, b = 1;
    for (uint64_t i = 0; i < n / 8; i++) {
        a = (a ^ w[i]) * 0x9e3779b97f4a7c15ull;
        b += a ^ a >> 32;
    }
    for (uint64_t i = n & ~7ull; i < n; i++) b = b * 257 + ((const uint8_t *)p)[i];
    return b;
}

static void capMem(KsMem *m, uint32_t op) {  // the memory, if it has changed since it was last written down
    if (!cap || !m) return;
    NSNumber *h = @(sum(m->buf.contents, m->buf.length));
    if ([[capSeen objectForKey:m] isEqual:h]) return;
    [capSeen setObject:h forKey:m];
    if (!op) return;
    struct ks_req q = { .a = { m->gpu } };
    capPut(op, &q, m->buf.contents, m->buf.length, NULL, 0);
}

static void capBefore(struct ks_req *q) {
    if (q->op == KS_BUILD) {
        const struct ks_geom *g = q->p[0];
        for (uint64_t i = 0; i < q->a[0]; i++) {
            capMem(find(g[i].vertices, NULL), CAP_MEM);
            if (g[i].indices) capMem(find(g[i].indices, NULL), CAP_MEM);
        }
    } else if (q->op == KS_BUILD_TOP)
        capMem(find(q->a[0], NULL), CAP_MEM);
    else if (q->op == KS_LAUNCH && ((struct ks_launch *)q->p[0])->hits >= capHits)
        for (KsMem *m in mems) capMem(m, CAP_MEM);
}

static void capRequest(struct ks_req *q) {
    static const uint8_t B[KS_FMTS] = { 0, 1, 2, 4, 2, 4, 8, 2, 4, 8, 4, 8, 16, 4, 8, 16, 1, 4, 2 };
    switch (q->op) {
    case KS_ALLOC:
    case KS_FREE:
    case KS_TEX_NEW:
    case KS_TEX_FREE:
    case KS_TEX_UNREF:
    case KS_PIPELINE_FREE:
    case KS_MOVE:
    case KS_BUILD_TOP:
        capPut(q->op, q, NULL, 0, NULL, 0);
        if (q->op == KS_TEX_NEW && capSeen) [capSeen setObject:@(B[q->a[4]]) forKey:@(q->r[0])];
        break;
    case KS_TEX_REF: capPut(q->op, q, q->p[0], q->p[0] ? 8 : 0, NULL, 0); break;
    case KS_MODULE: capPut(q->op, q, q->p[0], q->a[0], NULL, 0); break;
    case KS_PROGRAM: capPut(q->op, q, q->p[0], strlen(q->p[0]) + 1, NULL, 0); break;
    case KS_PIPELINE: capPut(q->op, q, q->p[0], q->a[0] * 4, NULL, 0); break;
    case KS_BUILD: capPut(q->op, q, q->p[0], q->a[0] * sizeof(struct ks_geom), NULL, 0); break;
    case KS_TEX_COPY: {
        const struct ks_copy *c = q->p[0];
        if (!c->to_tex) break;
        uint64_t row = c->w * [[capSeen objectForKey:@(c->tex)] unsignedLongLongValue], h = MAX(c->h, 1), d = MAX(c->d, 1);
        char *t = malloc(row * h * d + 1);
        for (uint64_t z = 0; z < d; z++)
            for (uint64_t y = 0; y < h; y++) memcpy(t + (z * h + y) * row, (char *)c->mem + z * c->slice + y * c->pitch, row);
        capPut(q->op, q, c, sizeof *c, t, row * h * d);
        free(t);
        break;
    }
    case KS_PICTURE:
        if (capLaunches == 1 || capLaunches == 2 || capLaunches >= CAP_LAUNCHES - 1)
            capPut(q->op, q, q->p[0], q->a[0] * q->a[1] * q->a[2], NULL, 0);
        break;
    case KS_LAUNCH: {
        if (((struct ks_launch *)q->p[0])->hits < capHits) break;
        capPut(q->op, q, q->p[0], sizeof(struct ks_launch), NULL, 0);
        capLaunches++;
        bool show = capLaunches == 1 || capLaunches == CAP_LAUNCHES;
        for (KsMem *m in mems) capMem(m, show ? CAP_AFTER : 0);
        break;
    }
    }
}

static void capOpen(uint32_t hits) {
    static bool once;
    if (once) return;
    once = true;
    NSString *d = [[folder stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"capture"];
    [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
    for (NSString *f in [NSFileManager.defaultManager contentsOfDirectoryAtPath:d error:nil])
        if ([f hasSuffix:@".ksc"]) return;
    capHits = hits;
    cap = fopen([d stringByAppendingFormat:@"/%ld.ksc", (long)time(NULL)].UTF8String, "wb");
    capSeen = [NSMapTable strongToStrongObjectsMapTable];
    fprintf(stderr, "ksgpu: capture %s\n", cap ? "on" : "could not be opened");
}

// ---- copies and the denoiser helper: these do not wait for the GPU's lock
static void rows(uint64_t n, uint64_t bytes, void (^f)(uint64_t from, uint64_t to)) {
    uint64_t k = MIN(MIN(bytes >> 20, 8), n);
    if (k < 2) {
        f(0, n);
        return;
    }
    dispatch_apply(k, DISPATCH_APPLY_AUTO, ^(size_t i) {
        f(n * i / k, n * (i + 1) / k);
    });
}

static int copy(struct ks_req *q) {
    char *to = (char *)q->a[0];
    const char *from = (const char *)q->a[1];
    uint64_t n = q->a[2];
    if (to < from + n && from < to + n) {
        memmove(to, from, n);
        return 0;
    }
    rows((n + 4095) / 4096, n, ^(uint64_t a, uint64_t b) {
        a *= 4096;
        b = MIN(b * 4096, n);
        memcpy(to + a, from + a, b - a);
    });
    return 0;
}

static int dnIn = -1, dnOut = -1, dnMem = -1;
static char *dnMap;
static uint64_t dnSize;
static NSLock *dnLock;

static bool pass(int fd, void *p, size_t n, bool in) {
    char *c = p;
    while (n) {
        ssize_t k = in ? read(fd, c, n) : write(fd, c, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        c += k;
        n -= k;
    }
    return true;
}

static void dnClose(void) {
    if (dnOut >= 0) close(dnOut);
    if (dnIn >= 0) close(dnIn);
    if (dnMap) munmap(dnMap, dnSize);
    if (dnMem >= 0) close(dnMem);
    dnIn = dnOut = dnMem = -1;
    dnMap = NULL;
    dnSize = 0;
}

static bool dnOpen(char *text) {  // the helper ends by itself when our end of the pipe closes
    if (dnOut >= 0) return true;
    NSString *exe = [[folder stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"ksgpu-denoise"];
    char name[32];
    snprintf(name, sizeof name, "/ksgpu.%d", getpid());
    int a[2], b[2];
    shm_unlink(name);
    dnMem = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    shm_unlink(name);
    if (dnMem < 0 || pipe(a) || pipe(b)) {
        strlcpy(text, strerror(errno), 512);
        return false;
    }
    posix_spawn_file_actions_t f;
    posix_spawnattr_t at;
    posix_spawn_file_actions_init(&f);
    posix_spawnattr_init(&at);
    sigset_t none, dfl;
    sigemptyset(&none);
    sigfillset(&dfl);
    posix_spawn_file_actions_adddup2(&f, a[0], 0);
    posix_spawn_file_actions_adddup2(&f, b[1], 1);
    posix_spawn_file_actions_adddup2(&f, 2, 2);
    posix_spawn_file_actions_adddup2(&f, dnMem, 3);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &dfl);
    posix_spawnattr_setflags(
        &at, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
    char *argv[] = { "ksgpu-denoise", NULL }, *env[] = { NULL };
    pid_t pid;
    int e = posix_spawn(&pid, exe.UTF8String, &f, &at, argv, env);
    posix_spawn_file_actions_destroy(&f);
    posix_spawnattr_destroy(&at);
    close(a[0]);
    close(b[1]);
    dnOut = a[1];
    dnIn = b[0];
    fcntl(dnOut, F_SETFD, FD_CLOEXEC);
    fcntl(dnIn, F_SETFD, FD_CLOEXEC);
    fcntl(dnMem, F_SETFD, FD_CLOEXEC);
    fcntl(dnOut, F_SETNOSIGPIPE, 1);
    struct dn_reply r = { 0 };
    if (e || !pass(dnIn, &r, sizeof r, true) || r.error) {
        snprintf(text, 512, "%s", e ? strerror(e) : r.error ? r.text : "the helper did not answer");
        dnClose();
        return false;
    }
    strlcpy(text, r.text, 512);
    return true;
}

static void line(char *to, uint64_t tp, const char *from, uint64_t fp, uint32_t w, uint64_t n) {
    if (tp == n && fp == n)
        memcpy(to, from, w * n);
    else
        for (uint32_t x = 0; x < w; x++) memcpy(to + x * tp, from + x * fp, n);
}

static int denoise(struct ks_req *q) {
    const struct ks_denoise d = *(const struct ks_denoise *)q->p[0];
    char *text = q->p[1];
    uint32_t w = d.w, h = d.h;
    uint64_t n = (uint64_t)w * h * 16, need = ((n * 4 + 16383) & ~16383ull) + DN_CONTROL;
    for (int again = 0; again < 2; again++) {
        if (!dnOpen(text)) return 1;
        if (dnSize != need) {  // a macOS shared memory gets its size once: another size needs another helper
            if (dnMap) {
                dnClose();
                if (!dnOpen(text)) return 1;
            }
            if (ftruncate(dnMem, need) ||
                (dnMap = mmap(NULL, need, PROT_READ | PROT_WRITE, MAP_SHARED, dnMem, 0)) == MAP_FAILED) {
                dnMap = NULL;
                strlcpy(text, "no shared memory", 512);
                dnClose();
                return 1;
            }
            dnSize = need;
        }
        char *m = dnMap;
        struct dn_control *ctl = (void *)(m + need - DN_CONTROL);
        ctl->progress = ctl->cancel = 0;
        rows(h, n, ^(uint64_t a, uint64_t b) {
            for (uint64_t y = a; y < b; y++) {
                line(m + y * w * 16, 16, d.in.mem + y * d.in.row, d.in.pixel, w, MIN(d.in.pixel, 16));
                if (d.albedo.mem)
                    line(m + n + y * w * 16, 16, d.albedo.mem + y * d.albedo.row, d.albedo.pixel, w, MIN(d.albedo.pixel, 16));
                if (d.normal.mem) line(m + n * 2 + y * w * 12, 12, d.normal.mem + y * d.normal.row, d.normal.pixel, w, 12);
            }
        });
        struct dn_request r = { w, h, d.albedo.mem != 0, d.normal.mem != 0, d.quality, d.clean };
        struct dn_reply a = { 0 };
        bool sent = pass(dnOut, &r, sizeof r, false);
        struct pollfd p = { dnIn, POLLIN };
        if (sent && d.state)
            while (poll(&p, 1, 20) == 0) {
                d.state[0] = ctl->progress;
                ctl->cancel = d.state[1];
            }
        if (!sent || !pass(dnIn, &a, sizeof a, true)) {
            dnClose();
            strlcpy(text, "the helper stopped", 512);
            continue;
        }
        if (a.error) {
            strlcpy(text, a.text, 512);
            return 1;
        }
        float k = d.blend;
        q->r[0] = a.ms * 1000;
        rows(h, n, ^(uint64_t s, uint64_t e) {
            for (uint64_t y = s; y < e; y++) {  // alpha stays as it was; blend 1 = the picture as it came
                const float *o = (const float *)(m + n * 3 + y * w * 16), *in = (const float *)(m + y * w * 16);
                char *to = d.out.mem + y * d.out.row;
                for (uint32_t x = 0; x < w; x++, o += 4, in += 4, to += d.out.pixel) {
                    float *t = (float *)to;
                    for (int c = 0; c < 3; c++) t[c] = o[c] + (in[c] - o[c]) * k;
                    if (!d.alpha_kept && d.out.pixel >= 16 && d.in.pixel >= 16) t[3] = in[3];
                }
            }
        });
        return 0;
    }
    return 1;
}

static int unlocked(struct ks_req *q) {
    if (q->op == KS_COPY) return copy(q);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dnLock = [NSLock new];
    });
    [dnLock lock];
    int e = !folder || (q->op == KS_DENOISE_OPEN ? !dnOpen(q->p[1]) : denoise(q));
    [dnLock unlock];
    return e;
}

static int run(struct ks_req *q) {
    if (q->op == KS_INIT) {
        int e = start(q);
        if (!e && q->a[1]) capOpen((uint32_t)q->a[1]);
        return e;
    }
    if (q->op == KS_PICTURE) return 0;
    if (!dev) return 1;
    if (q->op == KS_WAIT) {
        double us = 0;
        int e = launch_end(&us, q->p[1]);
        if (lost) {
            e = 1;
            lost = false;
        }
        q->r[0] = (uint64_t)us;
        return e;
    }
    if (q->op != KS_ALLOC && q->op != KS_USED) launch_end(NULL, NULL);  // an error stays for KS_WAIT
    switch (q->op) {
    case KS_ALLOC: {
        KsMem *m = [KsMem new];
        m->buf = [dev newBufferWithLength:MAX(q->a[0], 16)
                                  options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        if (!m->buf) FAIL("no memory: %llu bytes", q->a[0]);
        m->gpu = m->buf.gpuAddress;
        [mems insertObject:m atIndex:place(m->gpu)];
        keep(m->buf);
        used += m->buf.length;
        q->r[0] = m->gpu;
        q->r[1] = (uint64_t)m->buf.contents;
        return 0;
    }
    case KS_FREE: {
        NSUInteger i = place(q->a[0]);
        if (!i || mems[i - 1]->gpu != q->a[0]) FAIL("free of unknown memory");
        KsMem *m = mems[i - 1];
        for (NSArray *a in m->accels.allValues)
            for (id x in a)
                if ([x conformsToProtocol:@protocol(MTLAllocation)]) drop(x);
        used -= m->buf.length;
        drop(m->buf);
        [mems removeObjectAtIndex:i - 1];
        return 0;
    }
    case KS_USED: q->r[0] = used; return 0;
    case KS_TEX_NEW: {
        MTLTextureDescriptor *d = [MTLTextureDescriptor new];
        d.pixelFormat = format((uint32_t)q->a[4]);
        d.width = q->a[0];
        d.height = MAX(q->a[1], 1);
        d.depth = MAX(q->a[2], 1);
        d.mipmapLevelCount = MAX(q->a[3], 1);
        d.textureType = q->a[2] ? MTLTextureType3D : q->a[1] ? MTLTextureType2D : MTLTextureType1D;
        d.storageMode = MTLStorageModeShared;
        d.usage = MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
        if (d.width > 16384 || d.height > 16384 || (q->a[2] && MAX(d.width, MAX(d.height, d.depth)) > 2048))
            FAIL("texture too large: %llu x %llu x %llu", q->a[0], q->a[1], q->a[2]);
        id<MTLTexture> t = d.pixelFormat ? [dev newTextureWithDescriptor:d] : nil;
        if (!t) FAIL("texture %llu x %llu x %llu format %llu", q->a[0], q->a[1], q->a[2], q->a[4]);
        keep(t);
        used += t.allocatedSize;
        objects[@(next)] = t;
        q->r[0] = next++;
        return 0;
    }
    case KS_TEX_FREE: {
        id<MTLTexture> t = objects[@(q->a[0])];
        if (!t) return 1;
        used -= t.allocatedSize;
        drop(t);
        [objects removeObjectForKey:@(q->a[0])];
        return 0;
    }
    case KS_TEX_COPY: return tex_copy(q->p[0]);
    case KS_TEX_REF: return tex_ref(q);
    case KS_TEX_UNREF: {
        NSArray *r = refs[@(q->a[0])];
        if (!r) return 1;
        drop(r[0]);
        if ([r[3] boolValue]) drop(r[2]);
        [refs removeObjectForKey:@(q->a[0])];
        return 0;
    }
    case KS_MODULE: {
        const uint8_t *s = q->p[0];
        uint64_t h = 0xcbf29ce484222325ull, n = q->a[0];
        while (n && !s[n - 1]) n--;
        for (uint64_t i = 0; i < n; i++)
            if (s[i] != '\r') h = (h ^ s[i]) * 0x100000001b3ull;
        NSString *m = byHash[[NSString stringWithFormat:@"%016llx", h]];
        if (!m) {  // kept, so that it can be translated
            NSString *d = [[folder stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"unknown"];
            [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
            [[NSData dataWithBytes:s length:n] writeToFile:[d stringByAppendingFormat:@"/%016llx.ptx", h] atomically:YES];
            FAIL("unknown program, %llu bytes, hash %016llx, saved in unknown/", n, h);
        }
        [mods addObject:m];
        q->r[0] = mods.count - 1;
        return 0;
    }
    case KS_PROGRAM: {
        if (q->a[0] >= mods.count) return 1;
        KsProg *p = [KsProg new];
        p->module = mods[q->a[0]];
        p->name = [NSString stringWithFormat:@"%@_%s", p->module, (const char *)q->p[0]];
        for (NSUInteger i = 1; i < progs.count; i++)
            if ([progs[i]->name isEqualToString:p->name]) {
                q->r[0] = i;
                return 0;
            }
        [progs addObject:p];
        q->r[0] = progs.count - 1;
        return 0;
    }
    case KS_PIPELINE: return pipeline(q);
    case KS_PIPELINE_FREE: {
        KsPipe *k = objects[@(q->a[0])];
        if (!k) return 1;
        drop(k->table);
        [objects removeObjectForKey:@(q->a[0])];
        return 0;
    }
    case KS_BUILD: return build_shape(q);
    case KS_BUILD_TOP: return build_top(q);
    case KS_MOVE: {
        NSArray *a = owned(q->a[0]);
        if (!a) return 1;
        AsRef r = *(AsRef *)cpu(q->a[0]);
        q->r[0] = publish(q->a[1], a[0], r, a.count > 2 ? [a subarrayWithRange:NSMakeRange(2, a.count - 2)] : nil);
        return q->r[0] == 0;
    }
    case KS_LAUNCH: return launch(q);
    }
    return 1;
}

__attribute__((visibility("default"))) int32_t ks_entry(struct ks_req *q) {
    if (q->op == KS_COPY || q->op == KS_DENOISE || q->op == KS_DENOISE_OPEN) @autoreleasepool {
            int e = unlocked(q);
            q->ok = !e;
            return e;
        }
    @autoreleasepool {
        static dispatch_once_t once;
        dispatch_once(&once, ^{
            lock = [NSObject new];
        });
        @synchronized(lock) {
            q->ok = 0;
            if (cap) capBefore(q);
            int e = run(q);
            q->ok = !e;
            if (cap && !e) {
                capRequest(q);
                if (capLaunches > CAP_LAUNCHES || (capLaunches == CAP_LAUNCHES && q->op == KS_PICTURE)) capEnd("finished");
            }
            return e;
        }
    }
}
