// Shared by every translated KeyShot program: what OptiX and CUDA give a program, written for Metal.
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;

struct Hit {  // the ray and hit a program is called for
    float3 o, d, oo, od;  // world and object space ray
    float t, tmin, time;
    uint prim, kind, a0, a1, depth;
    ulong sbt, inst;  // SBT record, instance record
};
struct Ctx;
typedef void Prog(thread Ctx &, thread uchar *, thread uchar *);

struct AsRef {  // what an OptixTraversableHandle points to
    instance_acceleration_structure as;
    ulong instances;  // Inst[]
    uint custom, pad;  // 1 = has curves (needs the intersection program)
};

struct Inst {
    packed_float4 toWorld[3], toObject[3];
    uint sbtOffset, id;
    ulong pad;
};

struct Ctx {
    ulong scene, globals, sp, hitgroup, miss, callables;
    uint hitStride, missStride, callStride, inIS;
    uint2 idx, dim;
    thread uint *pl;
    Hit h;
    float bestT;  // while an intersection program runs
    uint newHit;
    visible_function_table<Prog> vt;
};

// what a cudaTextureObject points to; flags: 1 = coordinates in texels
struct TexRef {
    ulong tex, smp;
    uint flags, w, h, d;
};

// ---- PTX integer and conversion rules that C++ leaves open
static inline int p_f2s(float x) {
    return isnan(x) ? 0 : x >= 2147483648.0f ? 2147483647 : x <= -2147483648.0f ? int(0x80000000u) : int(x);
}

static inline uint p_f2u(float x) { return !(x > 0.0f) ? 0u : x >= 4294967296.0f ? 0xffffffffu : uint(x); }

/* PTX: 64 bits, NaN gives the top bit */
static inline long p_f2s64(float x) {
    return isnan(x)                       ? long(0x8000000000000000ul)
           : x >= 9223372036854775808.0f  ? 0x7fffffffffffffffl
           : x <= -9223372036854775808.0f ? long(0x8000000000000000ul)
                                          : long(x);
}

static inline ulong p_f2u64(float x) {
    return isnan(x) ? 0x8000000000000000ul : x <= 0.0f ? 0ul : x >= 18446744073709551616.0f ? 0xfffffffffffffffful : ulong(x);
}

static inline float p_u2f_rz(uint x) {
    uint s = x ? clz(x) : 0u;
    return s < 8u ? float(x & (0xffffff00u >> s)) : float(x);
}

template <typename T> static inline T p_shl(T x, uint n) { return n >= 8u * sizeof(T) ? T(0) : T(x << n); }

template <typename T> static inline T p_shr(T x, uint n) { return T(x >> min(n, uint(8u * sizeof(T) - 1u))); }

static inline ushort p_shr(ushort x, uint n) { return n >= 16u ? ushort(0) : ushort(x >> n); }

static inline uint p_shr(uint x, uint n) { return n >= 32u ? 0u : x >> n; }

static inline ulong p_shr(ulong x, uint n) { return n >= 64u ? 0ul : x >> n; }

static inline uint p_div(uint a, uint b) { return b ? a / b : 0xffffffffu; }

static inline uint p_rem(uint a, uint b) { return b ? a % b : a; }

static inline int p_div(int a, int b) { return b == 0 ? -1 : b == -1 ? int(0u - uint(a)) : a / b; }

static inline int p_rem(int a, int b) { return b == 0 ? a : b == -1 ? 0 : a % b; }

static inline uint p_bfe(uint x, uint pos, uint len) {
    pos &= 255u;
    len &= 255u;
    if (!len || pos > 31u) return 0u;
    x >>= pos;
    return len > 31u ? x : x & ((1u << len) - 1u);
}

static inline ulong p_bfe(ulong x, uint pos, uint len) {
    pos &= 255u;
    len &= 255u;
    if (!len || pos > 63u) return 0ul;
    x >>= pos;
    return len > 63u ? x : x & ((1ul << len) - 1ul);
}

static inline uint p_bfi(uint f, uint b, uint pos, uint len) {
    pos &= 255u;
    len &= 255u;
    if (!len || pos > 31u) return b;
    uint m = (len > 31u ? ~0u : (1u << len) - 1u) << pos;
    return (b & ~m) | ((f << pos) & m);
}

static inline ulong p_bfi(ulong f, ulong b, uint pos, uint len) {
    pos &= 255u;
    len &= 255u;
    if (!len || pos > 63u) return b;
    ulong m = (len > 63u ? ~0ul : (1ul << len) - 1ul) << pos;
    return (b & ~m) | ((f << pos) & m);
}

static inline uint p_prmt(uint a, uint b, uint c) {
    ulong v = ulong(a) | (ulong(b) << 32);
    uint r = 0u;
    for (uint i = 0u; i < 4u; i++) {
        uint s = c >> (4u * i);
        uint x = uint(v >> (8u * (s & 7u))) & 255u;
        if (s & 8u) x = (x & 128u) ? 255u : 0u;
        r |= x << (8u * i);
    }
    return r;
}

// ---- textures: 16 bytes at ref.tex and ref.smp are Metal resource ids
struct T1 {
    texture1d<float> t;
};

struct T2 {
    texture2d<float> t;
};

struct T3 {
    texture3d<float> t;
};

struct T1i {
    texture1d<int> t;
};

struct Sm {
    sampler s;
};

static inline float4 rt_tex1d_f32(ulong ref, float u, float lod) {
    device TexRef &x = *(device TexRef *)ref;
    return ((device T1 *)&x.tex)->t.sample(((device Sm *)&x.smp)->s, (x.flags & 1u) ? u / float(x.w) : u);
}

static inline int4 rt_tex1d_s32(ulong ref, float u, float lod) {
    device TexRef &x = *(device TexRef *)ref;
    float w = float(x.w);
    return ((device T1i *)&x.tex)->t.read(uint(clamp((x.flags & 1u) ? u : u * w, 0.0f, w - 1.0f)));
}

static inline float4 rt_tex2d_f32(ulong ref, float2 u, float lod) {
    device TexRef &x = *(device TexRef *)ref;
    return ((device T2 *)&x.tex)->t.sample(((device Sm *)&x.smp)->s, (x.flags & 1u) ? u / float2(x.w, x.h) : u, level(lod));
}

static inline float4 rt_tex3d_f32(ulong ref, float3 u, float lod) {
    device TexRef &x = *(device TexRef *)ref;
    return ((device T3 *)&x.tex)->t.sample(((device Sm *)&x.smp)->s, (x.flags & 1u) ? u / float3(x.w, x.h, x.d) : u, level(lod));
}

// ---- OptiX
static inline ulong rt_callable(thread Ctx &c, uint i) { return ulong(*(device uint *)(c.callables + ulong(i) * c.callStride)); }

static inline uint rt_transform_type(ulong h) { return h ? 4u : 0u; }  // only instances exist

static inline ulong rt_instance_transform(ulong h) { return h; }

static inline ulong rt_instance_inverse_transform(ulong h) { return h + 48ul; }

static inline ulong rt_static_transform(ulong) { return 0ul; }

static inline ulong rt_matrix_motion_transform(ulong) { return 0ul; }

static inline ulong rt_srt_motion_transform(ulong) { return 0ul; }

static inline uint rt_report(thread Ctx &c, float t, uint kind, uint a0, uint a1) {
    if (!(t >= c.h.tmin && t <= c.bestT)) return 0u;
    c.bestT = c.h.t = t;
    c.h.kind = kind;
    c.h.a0 = a0;
    c.h.a1 = a1;
    c.newHit = 1u;
    return 1u;
}

static inline float3 rt_mul(device packed_float4 *m, float3 v, float w) {
    float4 q = float4(v, w);
    return float3(dot(float4(m[0]), q), dot(float4(m[1]), q), dot(float4(m[2]), q));
}

static void rt_trace(thread Ctx &c, ulong handle, float3 o, float3 d, float tmin, float tmax, float time, uint mask, uint flags,
    uint sbtOffset, uint sbtStride, uint missIndex, thread uint *pl) {
    Hit saved = c.h;
    thread uint *savedPl = c.pl;
    Hit h;
    h.o = o;
    h.d = d;
    h.oo = o;
    h.od = d;
    h.t = tmax;
    h.tmin = tmin;
    h.time = time;
    h.prim = 0u;
    h.kind = 0u;
    h.a0 = 0u;
    h.a1 = 0u;
    h.depth = 0u;
    h.sbt = 0ul;
    h.inst = 0ul;
    bool hit = false;
    uint geom = 0u, in = 0u;
    if (handle != 0ul && tmax > tmin) {
        device AsRef &a = *(device AsRef *)handle;
        device Inst *inst = (device Inst *)a.instances;
        ray r(o, d, tmin, tmax);
        if (!a.custom) {
            intersector<triangle_data, instancing> x;
            x.assume_geometry_type(geometry_type::triangle);
            x.force_opacity(forced_opacity::opaque);
            x.accept_any_intersection((flags & 4u) != 0u);
            if (flags & 16u) x.set_triangle_cull_mode(triangle_cull_mode::back);
            if (flags & 32u) x.set_triangle_cull_mode(triangle_cull_mode::front);
            auto k = x.intersect(r, a.as, mask);
            if (k.type == intersection_type::triangle) {
                hit = true;
                h.t = k.distance;
                h.prim = k.primitive_id;
                geom = k.geometry_id;
                in = k.instance_id;
                h.kind = k.triangle_front_facing ? 0xfeu : 0xffu;
                h.a0 = as_type<uint>(k.triangle_barycentric_coord.x);
                h.a1 = as_type<uint>(k.triangle_barycentric_coord.y);
            }
        } else {
            intersection_params ip;
            ip.force_opacity(forced_opacity::opaque);
            ip.accept_any_intersection((flags & 4u) != 0u);
            if (flags & 16u) ip.set_triangle_cull_mode(triangle_cull_mode::back);
            if (flags & 32u) ip.set_triangle_cull_mode(triangle_cull_mode::front);
            intersection_query<triangle_data, instancing> q(r, a.as, mask, ip);
            uint kind = 0u, a0 = 0u, a1 = 0u;
            while (q.next()) {
                if (q.get_candidate_intersection_type() != intersection_type::bounding_box) {
                    q.commit_triangle_intersection();
                    continue;
                }
                uint ci = q.get_candidate_instance_id();
                c.h = h;
                c.h.oo = q.get_candidate_ray_origin();
                c.h.od = q.get_candidate_ray_direction();
                c.h.prim = q.get_candidate_primitive_id();
                c.h.inst = ulong(&inst[ci]);
                c.h.depth = 1u;
                c.h.sbt =
                    c.hitgroup + ulong(inst[ci].sbtOffset + sbtOffset + sbtStride * q.get_candidate_geometry_id()) * c.hitStride;
                c.bestT = q.get_committed_intersection_type() == intersection_type::none ? tmax : q.get_committed_distance();
                c.h.t = c.bestT;
                c.newHit = 0u;
                ulong none = 0ul;
                c.vt[*(device uint *)(c.h.sbt + 4ul)](c, (thread uchar *)&none, (thread uchar *)&none);
                if (c.newHit) {
                    q.commit_bounding_box_intersection(c.bestT);
                    kind = c.h.kind;
                    a0 = c.h.a0;
                    a1 = c.h.a1;
                }
            }
            auto k = q.get_committed_intersection_type();
            if (k != intersection_type::none) {
                hit = true;
                h.t = q.get_committed_distance();
                h.prim = q.get_committed_primitive_id();
                geom = q.get_committed_geometry_id();
                in = q.get_committed_instance_id();
                if (k == intersection_type::triangle) {
                    h.kind = q.is_committed_triangle_front_facing() ? 0xfeu : 0xffu;
                    float2 b = q.get_committed_triangle_barycentric_coord();
                    h.a0 = as_type<uint>(b.x);
                    h.a1 = as_type<uint>(b.y);
                } else {
                    h.kind = kind;
                    h.a0 = a0;
                    h.a1 = a1;
                }
            }
        }
        if (hit) {
            h.inst = ulong(&inst[in]);
            h.depth = 1u;
            h.sbt = c.hitgroup + ulong(inst[in].sbtOffset + sbtOffset + sbtStride * geom) * c.hitStride;
            h.oo = rt_mul(inst[in].toObject, o, 1.0f);
            h.od = rt_mul(inst[in].toObject, d, 0.0f);
        }
    }
    uint run = 0u;
    bool skip = false;
    if (hit) {
        run = *(device uint *)(h.sbt);
        skip = (flags & 8u) != 0u;
    } else {
        h.sbt = c.miss + ulong(missIndex) * c.missStride;
        run = *(device uint *)(h.sbt);
    }
    if (!skip && run != 0u) {
        c.h = h;
        c.pl = pl;
        ulong none = 0ul;
        c.vt[run](c, (thread uchar *)&none, (thread uchar *)&none);
    }
    c.h = saved;
    c.pl = savedPl;
}
