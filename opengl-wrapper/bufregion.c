/*
 * GL_KTX_buffer_region and WGL_ARB_buffer_region for the OpenGL backend (included by memdc_gl.c).
 *
 * Solid Edge uses this to save the rendered background ("backing store") and restore it on every
 * mouse movement before drawing highlights and the view cube on top. Without this extension
 * (provided by NVIDIA/AMD/Intel on Windows), those overlays are missing.
 *
 * GPU implementation: each region is an FBO sized to the drawing area (RGBA8 and/or
 * DEPTH24_STENCIL8). Save/restore via glBlitFramebuffer between the default framebuffer and the FBO,
 * in window coordinates (origin at bottom-left), so the region covers the entire drawing area:
 *   KTX: glReadBufferRegion(id, x, y, w, h)                -> save rectangle
 *        glDrawBufferRegion(id, x, y, w, h, xDest, yDest) -> restore saved rectangle (x,y,w,h) to (xDest,yDest)
 *   WGL: wglSaveBufferRegionARB(h, x, y, w, h)             -> save rectangle
 *        wglRestoreBufferRegionARB(h, x, y, w, h, xs, ys) -> restore saved rectangle from (xs,ys) to (x,y)
 */

#define GL_FRAMEBUFFER_ 0x8D40
#define GL_DRAW_FRAMEBUFFER_ 0x8CA9
#define GL_DRAW_FRAMEBUFFER_BINDING_ 0x8CA6
#define GL_RENDERBUFFER_ 0x8D41
#define GL_RENDERBUFFER_BINDING_ 0x8CA7
#define GL_COLOR_ATTACHMENT0_ 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT_ 0x821A
#define GL_RGBA8_ 0x8058
#define GL_DEPTH24_STENCIL8_ 0x88F0
#define GL_FRAMEBUFFER_COMPLETE_ 0x8CD5
#define GL_RASTERIZER_DISCARD_ 0x8C89
#define GL_FRAMEBUFFER_SRGB_ 0x8DB9
#define GL_STENCIL_BACK_WRITEMASK_ 0x8CA5

/* KTX region types and WGL bits */
#define KTX_FRONT 0
#define KTX_BACK 1
#define KTX_Z 2
#define KTX_STENCIL 3
#define WGL_FRONT_COLOR_BUFFER_BIT_ARB 0x1
#define WGL_BACK_COLOR_BUFFER_BIT_ARB 0x2
#define WGL_DEPTH_BUFFER_BIT_ARB 0x4
#define WGL_STENCIL_BUFFER_BIT_ARB 0x8

#define MAX_REGIONS 256

struct region
{
    BOOL used;
    unsigned bits;      /* WGL_*_BIT_ARB */
    GLuint fbo, color, depth;
    int w, h;
};

static struct region regions[MAX_REGIONS];
static unsigned br_saves, br_restores;

/* GL functions (loaded via wglGetProcAddress or exports) */
static void (APIENTRY *p_GenFramebuffers)(GLsizei, GLuint *);
static void (APIENTRY *p_DeleteFramebuffers)(GLsizei, const GLuint *);
static void (APIENTRY *p_BindFramebuffer)(GLenum, GLuint);
static void (APIENTRY *p_GenRenderbuffers)(GLsizei, GLuint *);
static void (APIENTRY *p_DeleteRenderbuffers)(GLsizei, const GLuint *);
static void (APIENTRY *p_BindRenderbuffer)(GLenum, GLuint);
static void (APIENTRY *p_RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
static void (APIENTRY *p_FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
static GLenum (APIENTRY *p_CheckFramebufferStatus)(GLenum);
static void (APIENTRY *p_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (APIENTRY *p_DrawBuffer)(GLenum);
static void (APIENTRY *p_Enable)(GLenum);
static void (APIENTRY *p_Disable)(GLenum);
static GLboolean (APIENTRY *p_IsEnabled)(GLenum);
static void (APIENTRY *p_GetBooleanv)(GLenum, GLboolean *);
static void (APIENTRY *p_ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);
static void (APIENTRY *p_DepthMask)(GLboolean);
static void (APIENTRY *p_StencilMask)(GLuint);
static void (APIENTRY *p_StencilMaskSeparate)(GLenum, GLuint);

static BOOL br_ready(void)
{
    static int status; /* 0 = unchecked, 1 = ok, -1 = unavailable */
    if (status) return status > 0;
    if (!r_GetCurrentContext || !r_GetCurrentContext()) return FALSE;
#define GLX(var, name) (var = (void *)r_GetProcAddress(name))
#define EXP(var, name) (var = (void *)GetProcAddress(real, name))
    if (GLX(p_GenFramebuffers, "glGenFramebuffers") && GLX(p_DeleteFramebuffers, "glDeleteFramebuffers") &&
        GLX(p_BindFramebuffer, "glBindFramebuffer") && GLX(p_GenRenderbuffers, "glGenRenderbuffers") &&
        GLX(p_DeleteRenderbuffers, "glDeleteRenderbuffers") && GLX(p_BindRenderbuffer, "glBindRenderbuffer") &&
        GLX(p_RenderbufferStorage, "glRenderbufferStorage") &&
        GLX(p_FramebufferRenderbuffer, "glFramebufferRenderbuffer") &&
        GLX(p_CheckFramebufferStatus, "glCheckFramebufferStatus") && GLX(p_BlitFramebuffer, "glBlitFramebuffer") &&
        GLX(p_StencilMaskSeparate, "glStencilMaskSeparate") &&
        EXP(p_DrawBuffer, "glDrawBuffer") && EXP(p_Enable, "glEnable") && EXP(p_Disable, "glDisable") &&
        EXP(p_IsEnabled, "glIsEnabled") && EXP(p_GetBooleanv, "glGetBooleanv") &&
        EXP(p_ColorMask, "glColorMask") && EXP(p_DepthMask, "glDepthMask") && EXP(p_StencilMask, "glStencilMask"))
        status = 1;
    else
        status = -1;
#undef GLX
#undef EXP
    TRACE("Buffer Regions %s\n", status > 0 ? "available (FBO + glBlitFramebuffer)" : "NOT available");
    return status > 0;
}

/* Size of the current drawing area (window or helper window of a memory DC). */
static void draw_area_size(int *w, int *h)
{
    RECT rc;
    HWND hwnd = WindowFromDC(r_GetCurrentDC());
    *w = *h = 0;
    if (hwnd && (orig_GetClientRect ? orig_GetClientRect(hwnd, &rc) : GetClientRect(hwnd, &rc)))
    {
        *w = rc.right - rc.left;
        *h = rc.bottom - rc.top;
        if (is_scaled_ctx())
        {
            if (*w > 0) *w = (*w + 1) >> 1;
            if (*h > 0) *h = (*h + 1) >> 1;
        }
    }
}

static struct region *region_get(unsigned id)
{
    if (!id || id > MAX_REGIONS || !regions[id - 1].used) return NULL;
    return &regions[id - 1];
}

static unsigned region_alloc(unsigned bits)
{
    unsigned i;
    EnterCriticalSection(&lock);
    for (i = 0; i < MAX_REGIONS; i++)
        if (!regions[i].used)
        {
            memset(&regions[i], 0, sizeof(regions[i]));
            regions[i].used = TRUE;
            regions[i].bits = bits;
            break;
        }
    LeaveCriticalSection(&lock);
    return i < MAX_REGIONS ? i + 1 : 0;
}

static void region_free(unsigned id)
{
    struct region *r = region_get(id);
    if (!r) return;
    if (r->fbo && r_GetCurrentContext()) p_DeleteFramebuffers(1, &r->fbo);
    if (r->color && r_GetCurrentContext()) p_DeleteRenderbuffers(1, &r->color);
    if (r->depth && r_GetCurrentContext()) p_DeleteRenderbuffers(1, &r->depth);
    r->used = FALSE;
}

/* Allocate region storage or grow it to at least (w,h) (contents are lost). */
static BOOL region_storage(struct region *r, int w, int h)
{
    GLint old_rb = 0;
    GLenum status;
    if (r->fbo && r->w >= w && r->h >= h) return TRUE;
    if (w < r->w) w = r->w;
    if (h < r->h) h = r->h;
    if (r->fbo) p_DeleteFramebuffers(1, &r->fbo);
    if (r->color) p_DeleteRenderbuffers(1, &r->color);
    if (r->depth) p_DeleteRenderbuffers(1, &r->depth);
    r->fbo = r->color = r->depth = 0;

    r_glGetIntegerv(GL_RENDERBUFFER_BINDING_, &old_rb);
    p_GenFramebuffers(1, &r->fbo);
    p_BindFramebuffer(GL_FRAMEBUFFER_, r->fbo);
    if (r->bits & (WGL_FRONT_COLOR_BUFFER_BIT_ARB | WGL_BACK_COLOR_BUFFER_BIT_ARB))
    {
        p_GenRenderbuffers(1, &r->color);
        p_BindRenderbuffer(GL_RENDERBUFFER_, r->color);
        p_RenderbufferStorage(GL_RENDERBUFFER_, GL_RGBA8_, w, h);
        p_FramebufferRenderbuffer(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_RENDERBUFFER_, r->color);
    }
    if (r->bits & (WGL_DEPTH_BUFFER_BIT_ARB | WGL_STENCIL_BUFFER_BIT_ARB))
    {
        p_GenRenderbuffers(1, &r->depth);
        p_BindRenderbuffer(GL_RENDERBUFFER_, r->depth);
        p_RenderbufferStorage(GL_RENDERBUFFER_, GL_DEPTH24_STENCIL8_, w, h);
        p_FramebufferRenderbuffer(GL_FRAMEBUFFER_, GL_DEPTH_STENCIL_ATTACHMENT_, GL_RENDERBUFFER_, r->depth);
    }
    if (!r->color) { p_DrawBuffer(GL_NONE); r_glReadBuffer(GL_NONE); }
    status = p_CheckFramebufferStatus(GL_FRAMEBUFFER_);
    p_BindRenderbuffer(GL_RENDERBUFFER_, old_rb);
    r->w = w;
    r->h = h;
    TRACE("Region storage %ux%u (bits %#x) -> %s\n", w, h, r->bits, status == GL_FRAMEBUFFER_COMPLETE_ ? "OK" : "INCOMPLETE");
    return status == GL_FRAMEBUFFER_COMPLETE_;
}

/* Default framebuffer buffer for the color bits (single-buffered: always GL_FRONT). */
static GLenum default_buffer(unsigned bits)
{
    GLboolean dbl = GL_FALSE;
    p_GetBooleanv(GL_DOUBLEBUFFER, &dbl);
    if (!dbl) return GL_FRONT;
    return (bits & WGL_BACK_COLOR_BUFFER_BIT_ARB) ? GL_BACK : GL_FRONT;
}

/* Copies a rectangle between the default framebuffer and the region. save = TRUE: window -> region. */
static BOOL region_blit(struct region *r, BOOL save, int sx, int sy, int w, int h, int dx, int dy)
{
    GLint read_fb = 0, draw_fb = 0, read_buf = GL_BACK, draw_buf = GL_BACK;
    GLboolean scissor = GL_FALSE, discard = GL_FALSE, srgb = GL_FALSE;
    GLboolean color_mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE }, depth_mask = GL_TRUE;
    GLint stencil_mask = ~0, stencil_mask_back = ~0;
    BOOL used_fast = FALSE, changed_rbuf = FALSE, changed_dbuf = FALSE;
    BOOL changed_cmask = FALSE, changed_dmask = FALSE, changed_smask = FALSE;
    GLbitfield mask = 0;
    GLenum buf, err = GL_NO_ERROR;
    int bw, bh;
    LARGE_INTEGER perf_t0, perf_t1;
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;

    if (w <= 0 || h <= 0) return TRUE;
    if (!current_md()) window_depth_copied(st, r, save, r->bits, save ? sx : dx, save ? sy : dy, w, h);
    if (perf) QueryPerformanceCounter(&perf_t0);
    draw_area_size(&bw, &bh);
    if (bw < sx + w) bw = sx + w;
    if (bh < sy + h) bh = sy + h;
    if (bw < dx + w) bw = dx + w;
    if (bh < dy + h) bh = dy + h;

    if (fast_bufregion && rcs && st && st->list_mode != GL_COMPILE)
    {
        used_fast = TRUE;
        read_fb = (GLint)st->read_fbo;
        draw_fb = (GLint)st->draw_fbo;
        if (!rcs->dbl_known)
        {
            GLboolean dbl = GL_FALSE;
            if (read_fb || draw_fb) p_BindFramebuffer(GL_FRAMEBUFFER_, 0);
            p_GetBooleanv(GL_DOUBLEBUFFER, &dbl);
            rcs->doublebuffer = dbl;
            rcs->dbl_known = TRUE;
            if (!rcs->state_valid)
            {
                r_glGetIntegerv(GL_READ_BUFFER, &read_buf);
                r_glGetIntegerv(GL_DRAW_BUFFER, &draw_buf);
                rcs->read_buffer = (GLenum)read_buf;
                current_draw_buffer = (GLenum)draw_buf;
            }
            if (read_fb || draw_fb)
            {
                p_BindFramebuffer(GL_READ_FRAMEBUFFER_, read_fb);
                p_BindFramebuffer(GL_DRAW_FRAMEBUFFER_, draw_fb);
            }
        }
        if (!rcs->state_valid)
        {
            if (read_fb || draw_fb) p_BindFramebuffer(GL_FRAMEBUFFER_, 0);
            r_glGetIntegerv(GL_READ_BUFFER, &read_buf);
            r_glGetIntegerv(GL_DRAW_BUFFER, &draw_buf);
            rcs->read_buffer = (GLenum)read_buf;
            current_draw_buffer = (GLenum)draw_buf;
            rcs->scissor_en = p_IsEnabled(GL_SCISSOR_TEST);
            rcs->discard_en = p_IsEnabled(GL_RASTERIZER_DISCARD_);
            rcs->srgb_en = p_IsEnabled(GL_FRAMEBUFFER_SRGB_);
            p_GetBooleanv(GL_COLOR_WRITEMASK, rcs->color_mask);
            p_GetBooleanv(GL_DEPTH_WRITEMASK, &rcs->depth_mask);
            r_glGetIntegerv(GL_STENCIL_WRITEMASK, (GLint *)&rcs->stencil_mask_front);
            r_glGetIntegerv(GL_STENCIL_BACK_WRITEMASK_, (GLint *)&rcs->stencil_mask_back);
            rcs->state_valid = TRUE;
        }
        read_buf = (GLint)rcs->read_buffer;
        draw_buf = (GLint)current_draw_buffer;
        scissor = rcs->scissor_en;
        discard = rcs->discard_en;
        srgb = rcs->srgb_en;
        memcpy(color_mask, rcs->color_mask, sizeof(color_mask));
        depth_mask = rcs->depth_mask;
        stencil_mask = (GLint)rcs->stencil_mask_front;
        stencil_mask_back = (GLint)rcs->stencil_mask_back;
        buf = !rcs->doublebuffer ? GL_FRONT :
              ((r->bits & WGL_BACK_COLOR_BUFFER_BIT_ARB) ? GL_BACK : GL_FRONT);
    }
    else
    {
        if (debug) r_glGetError();
        r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &read_fb);
        r_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &draw_fb);
        p_BindFramebuffer(GL_FRAMEBUFFER_, 0);
        r_glGetIntegerv(GL_READ_BUFFER, &read_buf);
        r_glGetIntegerv(GL_DRAW_BUFFER, &draw_buf);
        scissor = p_IsEnabled(GL_SCISSOR_TEST);
        discard = p_IsEnabled(GL_RASTERIZER_DISCARD_);
        srgb = p_IsEnabled(GL_FRAMEBUFFER_SRGB_);
        p_GetBooleanv(GL_COLOR_WRITEMASK, color_mask);
        p_GetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
        r_glGetIntegerv(GL_STENCIL_WRITEMASK, &stencil_mask);
        r_glGetIntegerv(GL_STENCIL_BACK_WRITEMASK_, &stencil_mask_back);
        if (debug) r_glGetError();
        /* GL_DOUBLEBUFFER describes the bound framebuffer: query it before region_storage() binds the FBO. */
        buf = default_buffer(r->bits);
    }

    if (!region_storage(r, bw, bh))
    {
        p_BindFramebuffer(GL_READ_FRAMEBUFFER_, read_fb);
        p_BindFramebuffer(GL_DRAW_FRAMEBUFFER_, draw_fb);
        return FALSE;
    }

    if (scissor) p_Disable(GL_SCISSOR_TEST);
    if (discard) p_Disable(GL_RASTERIZER_DISCARD_);
    if (srgb) p_Disable(GL_FRAMEBUFFER_SRGB_);
    changed_cmask = !(color_mask[0] && color_mask[1] && color_mask[2] && color_mask[3]);
    changed_dmask = !depth_mask;
    changed_smask = ((GLuint)stencil_mask != ~0u || (GLuint)stencil_mask_back != ~0u);
    if (changed_cmask || !used_fast) p_ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (changed_dmask || !used_fast) p_DepthMask(GL_TRUE);
    if (changed_smask || !used_fast) p_StencilMask(~0u);

    if (r->bits & (WGL_FRONT_COLOR_BUFFER_BIT_ARB | WGL_BACK_COLOR_BUFFER_BIT_ARB)) mask |= GL_COLOR_BUFFER_BIT;
    if (r->bits & WGL_DEPTH_BUFFER_BIT_ARB) mask |= GL_DEPTH_BUFFER_BIT;
    if (r->bits & WGL_STENCIL_BUFFER_BIT_ARB) mask |= GL_STENCIL_BUFFER_BIT;

    if (save)
    {
        p_BindFramebuffer(GL_READ_FRAMEBUFFER_, 0);
        if ((mask & GL_COLOR_BUFFER_BIT) && ((GLenum)read_buf != buf || !used_fast))
        {
            r_glReadBuffer(buf);
            changed_rbuf = TRUE;
        }
        p_BindFramebuffer(GL_DRAW_FRAMEBUFFER_, r->fbo);
    }
    else
    {
        p_BindFramebuffer(GL_READ_FRAMEBUFFER_, r->fbo);
        p_BindFramebuffer(GL_DRAW_FRAMEBUFFER_, 0);
        if ((mask & GL_COLOR_BUFFER_BIT) && ((GLenum)draw_buf != buf || !used_fast))
        {
            p_DrawBuffer(buf);
            changed_dbuf = TRUE;
        }
    }
    if (!save && (mask & GL_DEPTH_BUFFER_BIT)) wmgl_keep_copied_depth();
    p_BlitFramebuffer(sx, sy, sx + w, sy + h, dx, dy, dx + w, dy + h, mask, GL_NEAREST);
    if (!save)
    {
        struct memdc *md = current_md();
        if (md)
        {
            /* The restored rectangle ignores the scissor, so a partial copy_back would lose it. */
            md->gl_dirty = TRUE;
            md->dirty_full = TRUE;
        }
        else if (mask & GL_COLOR_BUFFER_BIT)
        {
            rpix_invalidate_default_fb();
            if (is_wmgl && buf == GL_FRONT) front_dirty = TRUE;
        }
        if (mask & GL_DEPTH_BUFFER_BIT) depth_mark_dirty(TRUE, GL_DEPTH_BUFFER_BIT);
    }
    if (debug) err = r_glGetError();

    /* Restore state: first read/draw buffers of the default framebuffer (only if modified), then bindings. */
    if (changed_rbuf || changed_dbuf || !used_fast)
    {
        p_BindFramebuffer(GL_FRAMEBUFFER_, 0);
        if (changed_rbuf || !used_fast) r_glReadBuffer(read_buf);
        if (changed_dbuf || !used_fast) p_DrawBuffer(draw_buf);
    }
    p_BindFramebuffer(GL_READ_FRAMEBUFFER_, read_fb);
    p_BindFramebuffer(GL_DRAW_FRAMEBUFFER_, draw_fb);
    if (changed_cmask || !used_fast) p_ColorMask(color_mask[0], color_mask[1], color_mask[2], color_mask[3]);
    if (changed_dmask || !used_fast) p_DepthMask(depth_mask);
    if (changed_smask || !used_fast)
    {
        p_StencilMaskSeparate(GL_FRONT, stencil_mask);
        p_StencilMaskSeparate(GL_BACK, stencil_mask_back);
    }
    if (scissor) p_Enable(GL_SCISSOR_TEST);
    if (discard) p_Enable(GL_RASTERIZER_DISCARD_);
    if (srgb) p_Enable(GL_FRAMEBUFFER_SRGB_);

    if (save ? LOG_OFTEN(br_saves) : LOG_OFTEN(br_restores))
        TRACE("Region %s #%u: (%d,%d %dx%d) -> (%d,%d), bits %#x, buffer %#x, GL error %#x\n",
              save ? "save" : "restore", save ? br_saves : br_restores,
              sx, sy, w, h, dx, dy, r->bits, buf, err);
    if (perf)
    {
        QueryPerformanceCounter(&perf_t1);
        InterlockedIncrement(save ? &perf_reg_save_calls : &perf_reg_restore_calls);
        InterlockedExchangeAdd64(&perf_reg_qpc, perf_t1.QuadPart - perf_t0.QuadPart);
    }
    return err == GL_NO_ERROR;
}

/* ---- GL_KTX_buffer_region ---- */
static GLuint APIENTRY ktx_BufferRegionEnabled(void)
{
    return br_ready() ? 1 : 0;
}

static GLuint APIENTRY ktx_NewBufferRegion(GLenum type)
{
    static const unsigned bits[] = { WGL_FRONT_COLOR_BUFFER_BIT_ARB, WGL_BACK_COLOR_BUFFER_BIT_ARB,
                                     WGL_DEPTH_BUFFER_BIT_ARB, WGL_STENCIL_BUFFER_BIT_ARB };
    unsigned id;
    if (!br_ready() || type > KTX_STENCIL) return 0;
    id = region_alloc(bits[type]);
    TRACE("glNewBufferRegion(type %u) -> %u\n", type, id);
    return id;
}

static void APIENTRY ktx_DeleteBufferRegion(GLuint id)
{
    region_free(id);
}

static void APIENTRY ktx_ReadBufferRegion(GLuint id, GLint x, GLint y, GLsizei w, GLsizei h)
{
    struct region *r = region_get(id);
    if (!r) return;
    if (is_scaled_ctx() && w > 0 && h > 0)
    {
        int nx = x >> 1, ny = y >> 1;
        w = ((x + w + 1) >> 1) - nx;
        h = ((y + h + 1) >> 1) - ny;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        x = nx; y = ny;
    }
    region_blit(r, TRUE, x, y, w, h, x, y);
}

static void APIENTRY ktx_DrawBufferRegion(GLuint id, GLint x, GLint y, GLsizei w, GLsizei h, GLint xd, GLint yd)
{
    struct region *r = region_get(id);
    if (!r) return;
    if (is_scaled_ctx() && w > 0 && h > 0)
    {
        int nx = x >> 1, ny = y >> 1;
        w = ((x + w + 1) >> 1) - nx;
        h = ((y + h + 1) >> 1) - ny;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        x = nx; y = ny;
        xd >>= 1; yd >>= 1;
    }
    region_blit(r, FALSE, x, y, w, h, xd, yd);
}

/* ---- WGL_ARB_buffer_region ---- */
static HANDLE WINAPI arb_CreateBufferRegion(HDC hdc, int plane, UINT type)
{
    unsigned id;
    if (plane != 0 || !type || (type & ~0xfu) || !br_ready()) return NULL;
    id = region_alloc(type);
    TRACE("wglCreateBufferRegionARB(%p, type %#x) -> %u\n", hdc, type, id);
    return id ? (HANDLE)(UINT_PTR)id : NULL;
}

static VOID WINAPI arb_DeleteBufferRegion(HANDLE h)
{
    region_free((unsigned)(UINT_PTR)h);
}

static BOOL WINAPI arb_SaveBufferRegion(HANDLE h, int x, int y, int w, int hh)
{
    struct region *r = region_get((unsigned)(UINT_PTR)h);
    if (!r) return FALSE;
    if (is_scaled_ctx() && w > 0 && hh > 0)
    {
        int nx = x >> 1, ny = y >> 1;
        w = ((x + w + 1) >> 1) - nx;
        hh = ((y + hh + 1) >> 1) - ny;
        if (w < 1) w = 1;
        if (hh < 1) hh = 1;
        x = nx; y = ny;
    }
    return region_blit(r, TRUE, x, y, w, hh, x, y);
}

static BOOL WINAPI arb_RestoreBufferRegion(HANDLE h, int x, int y, int w, int hh, int xs, int ys)
{
    struct region *r = region_get((unsigned)(UINT_PTR)h);
    if (!r) return FALSE;
    if (is_scaled_ctx() && w > 0 && hh > 0)
    {
        int nxs = xs >> 1, nys = ys >> 1;
        w = ((xs + w + 1) >> 1) - nxs;
        hh = ((ys + hh + 1) >> 1) - nys;
        if (w < 1) w = 1;
        if (hh < 1) hh = 1;
        xs = nxs; ys = nys;
        x >>= 1; y >>= 1;
    }
    return region_blit(r, FALSE, xs, ys, w, hh, x, y);
}

/* ---- Extension strings ---- */
static const char *(WINAPI *r_GetExtensionsStringARB)(HDC);
static const char *(WINAPI *r_GetExtensionsStringEXT)(void);

static const char *with_ext(const char *base, const char *ext, const char **cache_basis, char **cache)
{
    if (!base) return base;
    if (strstr(base, ext)) return base;
    EnterCriticalSection(&lock);
    if (*cache_basis != base || !*cache)
    {
        size_t n = strlen(base) + strlen(ext) + 2;
        char *buf = malloc(n);
        if (buf)
        {
            snprintf(buf, n, "%s%s%s", base, (*base && base[strlen(base) - 1] != ' ') ? " " : "", ext);
            free(*cache);
            *cache = buf;
            *cache_basis = base;
        }
    }
    LeaveCriticalSection(&lock);
    return *cache ? *cache : base;
}

static const char *WINAPI my_GetExtensionsStringARB(HDC hdc)
{
    static const char *b; static char *c;
    return with_ext(r_GetExtensionsStringARB ? r_GetExtensionsStringARB(hdc) : "", "WGL_ARB_buffer_region", &b, &c);
}

static const char *WINAPI my_GetExtensionsStringEXT(void)
{
    static const char *b; static char *c;
    return with_ext(r_GetExtensionsStringEXT ? r_GetExtensionsStringEXT() : "", "WGL_ARB_buffer_region", &b, &c);
}

static const GLubyte *gl_extensions_with_ktx(const GLubyte *s)
{
    static const char *b; static char *c;
    return (const GLubyte *)with_ext((const char *)s, "GL_KTX_buffer_region", &b, &c);
}

/* Returns our own functions for all buffer-region names (with/without ARB/EXT suffix), otherwise NULL. */
static PROC bufregion_proc(const char *name, PROC backend)
{
    static const struct { const char *name; PROC f; } tab[] = {
        { "glBufferRegionEnabled", (PROC)ktx_BufferRegionEnabled },
        { "glNewBufferRegion", (PROC)ktx_NewBufferRegion },
        { "glDeleteBufferRegion", (PROC)ktx_DeleteBufferRegion },
        { "glReadBufferRegion", (PROC)ktx_ReadBufferRegion },
        { "glDrawBufferRegion", (PROC)ktx_DrawBufferRegion },
        { "wglCreateBufferRegion", (PROC)arb_CreateBufferRegion },
        { "wglDeleteBufferRegion", (PROC)arb_DeleteBufferRegion },
        { "wglSaveBufferRegion", (PROC)arb_SaveBufferRegion },
        { "wglRestoreBufferRegion", (PROC)arb_RestoreBufferRegion },
    };
    size_t i, n;
    if (!strcmp(name, "wglGetExtensionsStringARB"))
    {
        if (backend && !r_GetExtensionsStringARB) r_GetExtensionsStringARB = (void *)backend;
        return (PROC)my_GetExtensionsStringARB;
    }
    if (!strcmp(name, "wglGetExtensionsStringEXT"))
    {
        if (backend && !r_GetExtensionsStringEXT) r_GetExtensionsStringEXT = (void *)backend;
        return (PROC)my_GetExtensionsStringEXT;
    }
    for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
    {
        n = strlen(tab[i].name);
        if (!strncmp(name, tab[i].name, n) &&
            (!name[n] || !strcmp(name + n, "ARB") || !strcmp(name + n, "EXT")))
            return br_ready() ? tab[i].f : NULL;
    }
    return NULL;
}
