
struct Launch {
    ulong scene, globals, stack, hitgroup, miss, callables, raygen;
    uint hitStride, missStride, callStride, stackBytes;
    uint2 dim;
    uint from, to;
};

// One OptiX launch. A fixed number of threads take the next block of the picture until none is left: each thread keeps its own
// piece of stack, so that the stacks stay in the GPU's cache.
kernel void rt_launch(constant Launch &L [[buffer(0)]], visible_function_table<Prog> vt [[buffer(1)]],
    device atomic_uint &next [[buffer(2)]], uint thr [[thread_position_in_grid]], uint lane [[thread_index_in_simdgroup]],
    uint lanes [[threads_per_simdgroup]]) {
    uint bh = max(lanes / 8u, 1u), across = (L.dim.x + 7u) / 8u;  // blocks of 8 x bh pixels, one pixel per lane
    for (;;) {
        uint b = simd_is_first() ? atomic_fetch_add_explicit(&next, 1u, memory_order_relaxed) : 0u;
        b = simd_broadcast_first(b) + L.from * across;
        uint2 at = uint2(b % across * 8u + lane % 8u, b / across * bh + lane / 8u);
        if (b / across * bh >= L.to * bh) break;
        if (at.x >= L.dim.x || at.y >= L.dim.y) continue;
        Ctx c = {};
        c.vt = vt;
        c.scene = L.scene;
        c.globals = L.globals;
        c.sp = L.stack + ulong(thr) * L.stackBytes;
        c.hitgroup = L.hitgroup;
        c.miss = L.miss;
        c.callables = L.callables;
        c.hitStride = L.hitStride;
        c.missStride = L.missStride;
        c.callStride = L.callStride;
        c.idx = at;
        c.dim = L.dim;
        c.h.sbt = L.raygen;
        ulong none = 0ul;
        vt[*(device uint *)L.raygen](c, (thread uchar *)&none, (thread uchar *)&none);
    }
}
