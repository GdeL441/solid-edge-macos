/*
 * opengl32.dll wrapper for WineMetalGL (WGL): emulates PFD_DRAW_TO_BITMAP for memory DCs and applies
 * Solid Edge viewport/HUD/Sketch/exit/Retina fixes.
 *
 * Solid Edge renders the view cube / coordinate axes, SaveAsImage, and thumbnails via OpenGL into a bitmap
 * (memory DC, ChoosePixelFormat with PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT).
 * WineMetalGL's WGL only draws into windows and pbuffers -> ChoosePixelFormat returns 0, SetPixelFormat returns FALSE.
 *
 * This DLL is named opengl32.dll and sits next to Edge.exe; WineMetalGL's real opengl32.dll sits next to it as
 * wmgl_opengl32.dll. All exports other than those intercepted here are forwarded to wmgl_opengl32 via .def forwarders.
 * For memory DCs:
 *   - Choose/Describe/Set/GetPixelFormat return or store a normal window format,
 *   - wglCreateContext creates a hidden helper window sized to the bitmap and creates the context there,
 *   - wglMakeCurrent makes the helper window current,
 *   - on glFlush/glFinish/SwapBuffers, when switching the current context, and on delete, the image is copied
 *     into the memory DC's bitmap via glReadPixels.
 * Logging: environment variable MEMDC_GL_DEBUG=1 -> stderr.
 */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define COBJMACROS
#include <windows.h>
#include <mshtml.h>
#include <GL/gl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tmmintrin.h>


#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_BGR
#define GL_BGR 0x80E0
#endif
#define GL_PACK_ROW_LENGTH_ 0x0D02
#define GL_PACK_SKIP_ROWS_ 0x0D03
#define GL_PACK_SKIP_PIXELS_ 0x0D04
#define GL_READ_FRAMEBUFFER_ 0x8CA8
#define GL_READ_FRAMEBUFFER_BINDING_ 0x8CAA
#define GL_PIXEL_PACK_BUFFER_ 0x88EB
#define GL_PIXEL_PACK_BUFFER_BINDING_ 0x88ED

#define BITMAP_FLAGS (PFD_DRAW_TO_BITMAP | PFD_SUPPORT_GDI | PFD_GENERIC_FORMAT)

/* ---- real functions from wmgl_opengl32.dll ---- */
static HMODULE real;
static int   (WINAPI *r_ChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR *);
static int   (WINAPI *r_DescribePixelFormat)(HDC, int, UINT, PIXELFORMATDESCRIPTOR *);
static int   (WINAPI *r_GetPixelFormat)(HDC);
static BOOL  (WINAPI *r_SetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR *);
static HGLRC (WINAPI *r_CreateContext)(HDC);
static BOOL  (WINAPI *r_DeleteContext)(HGLRC);
static BOOL  (WINAPI *r_MakeCurrent)(HDC, HGLRC);
static HDC   (WINAPI *r_GetCurrentDC)(void);
static HGLRC (WINAPI *r_GetCurrentContext)(void);
static BOOL  (WINAPI *r_SwapBuffers)(HDC);
static BOOL  (WINAPI *r_ShareLists)(HGLRC, HGLRC);
static PROC  (WINAPI *r_GetProcAddress)(LPCSTR);
static void  (APIENTRY *r_glFlush)(void);
static const GLubyte *(APIENTRY *r_glGetString)(GLenum);
static HGLRC (WINAPI *r_CreateLayerContext)(HDC, int);
static BOOL  (WINAPI *r_DescribeLayerPlane)(HDC, int, int, UINT, LAYERPLANEDESCRIPTOR *);
static BOOL  (WINAPI *r_SwapLayerBuffers)(HDC, UINT);
static BOOL  (WINAPI *r_RealizeLayerPalette)(HDC, int, BOOL);
static int   (WINAPI *r_SetLayerPaletteEntries)(HDC, int, int, int, const COLORREF *);
static int   (WINAPI *r_GetLayerPaletteEntries)(HDC, int, int, int, COLORREF *);
static void  (APIENTRY *r_glFinish)(void);
static void  (APIENTRY *r_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
static void  (APIENTRY *r_glGetIntegerv)(GLenum, GLint *);
static void  (APIENTRY *r_glGetFloatv)(GLenum, GLfloat *);
static void  (APIENTRY *r_glReadBuffer)(GLenum);
static void  (APIENTRY *r_glPixelStorei)(GLenum, GLint);
static GLenum (APIENTRY *r_glGetError)(void);
static void  (APIENTRY *r_glViewport)(GLint, GLint, GLsizei, GLsizei);
static void  (APIENTRY *r_glScissor)(GLint, GLint, GLsizei, GLsizei);
static void  (APIENTRY *r_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
static void  (APIENTRY *r_glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
static void  (APIENTRY *r_glCopyTexImage2D)(GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint);
static void  (APIENTRY *r_glCopyTexSubImage2D)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei);
static void  (APIENTRY *r_glBindTexture)(GLenum, GLuint);
static void  (APIENTRY *r_glDeleteTextures)(GLsizei, const GLuint *);
static void  (APIENTRY *r_glColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);
static void  (APIENTRY *r_glDepthMask)(GLboolean);
static void  (APIENTRY *r_glStencilMask)(GLuint);
static void  (APIENTRY *r_StencilMaskSeparate)(GLenum, GLuint);
static void  (APIENTRY *r_glNewList)(GLuint, GLenum);
static void  (APIENTRY *r_glEndList)(void);
static void  (APIENTRY *r_glPushAttrib)(GLbitfield);
static void  (APIENTRY *r_glPopAttrib)(void);
static void  (APIENTRY *r_glClear)(GLbitfield);
static void  (APIENTRY *r_glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf);
static void  (APIENTRY *r_glDrawArrays)(GLenum, GLint, GLsizei);
static void  (APIENTRY *r_glDrawElements)(GLenum, GLsizei, GLenum, const GLvoid *);
static void  (APIENTRY *r_glDrawRangeElements)(GLenum, GLuint, GLuint, GLsizei, GLenum, const GLvoid *);
static void  (APIENTRY *r_glRectf)(GLfloat, GLfloat, GLfloat, GLfloat);
static void  (APIENTRY *r_glRectd)(GLdouble, GLdouble, GLdouble, GLdouble);
static void  (APIENTRY *r_glRecti)(GLint, GLint, GLint, GLint);
static void  (APIENTRY *r_glBitmap)(GLsizei, GLsizei, GLfloat, GLfloat, GLfloat, GLfloat, const GLubyte *);
static HGLRC (WINAPI *r_CreateContextAttribsARB)(HDC, HGLRC, const int *);

static int debug;
static int perf;
static int perf_ui;
#define TRACE(...) do { if (debug) { fprintf(stderr, "memdc_gl: [%lu] ", (unsigned long)GetTickCount()); fprintf(stderr, __VA_ARGS__); fflush(stderr); } } while (0)

enum cb_caller { CB_FLUSH = 0, CB_FINISH, CB_SWAP, CB_MAKECURRENT, CB_DELETE, CB_COUNT };
static LARGE_INTEGER perf_qpc_freq;
static volatile LONG perf_stretch_calls;
static volatile LONGLONG perf_stretch_pixels;
static volatile LONGLONG perf_stretch_qpc;
static volatile LONG perf_cb_calls[CB_COUNT];
static volatile LONGLONG perf_cb_qpc;
static volatile LONG perf_swap_win;
static volatile LONG perf_swap_mem;
static volatile LONG perf_wmgl_front_swap;
static volatile LONG perf_dup_skipped;
static volatile LONG perf_flush;
static volatile LONG perf_finish;
static volatile LONG perf_readpix_calls;
static volatile LONGLONG perf_readpix_qpc;
static volatile LONG perf_reg_save_calls;
static volatile LONG perf_reg_restore_calls;
static volatile LONGLONG perf_reg_qpc;
static volatile LONG perf_blit_calls;
static volatile LONGLONG perf_blit_qpc;
static volatile LONGLONG perf_wmgl_fswap_qpc;
static volatile LONGLONG perf_finish_qpc;
static volatile LONG perf_seed_calls;
static volatile LONG perf_seed_skipped;
static volatile LONG perf_seed_partial;
static volatile LONGLONG perf_seed_qpc;
static volatile LONG perf_rpix_hit;
static volatile LONG perf_rpix_miss;
static volatile LONGLONG perf_rpix_hit_qpc;
static volatile LONG perf_wev_total;
static volatile LONG perf_wev_skip;
static volatile LONG perf_cover_runs;
static volatile LONGLONG perf_cover_qpc;
static volatile LONG perf_remote_scans;
static volatile LONG perf_layered_calls;
static volatile LONG perf_layered_snapped;
static volatile LONG perf_exstyle_flips;

static void perf_tick(void);

/* Diagnostics: returns TRUE for the first 3 calls and every 500th thereafter (counter per call site). */
#define LOG_OFTEN(counters) (debug && (++(counters) <= 3 || (counters) % 500 == 0))

/* Diagnostics: log each name only once (small list, only with MEMDC_GL_DEBUG). */
static BOOL erstes_mal(const char *name)
{
    static char *names[1024];
    static int count;
    int i;
    if (!debug || !name) return FALSE;
    for (i = 0; i < count; i++) if (!strcmp(names[i], name)) return FALSE;
    if (count < 1024 && (names[count] = malloc(strlen(name) + 1))) strcpy(names[count++], name);
    return TRUE;
}

/* ---- Management: memory DCs and contexts ---- */
struct memdc
{
    HDC hdc;            /* application's memory DC */
    int fmt;            /* stored backend pixel format */
    HWND wnd;           /* hidden helper window */
    HDC wdc;            /* its DC (CS_OWNDC) */
    int w, h;           /* current size of the helper window */
    BOOL gl_dirty;      /* GL drew since last copy_back / seed */
    BOOL scissor_enabled;
    RECT scissor_rect;
    BOOL dirty_full;
    RECT dirty_rect;
    BOOL seeded_once;   /* tile_hashes populated for (hash_w, hash_h) */
    uint64_t *tile_hashes;
    int n_tiles;
    int tile_nx, tile_ny;
    int hash_w, hash_h;
    struct memdc *next;
};

struct ctx
{
    HGLRC rc;
    struct memdc *md;
    struct ctx *next;
};

static CRITICAL_SECTION lock;
static struct memdc *memdcs;
static struct ctx *ctxs;
static DWORD tls_cur = TLS_OUT_OF_INDEXES;   /* current memory DC of the thread */

static BOOL is_memdc(HDC hdc)
{
    return hdc && GetObjectType(hdc) == OBJ_MEMDC;
}

static struct memdc *find_memdc(HDC hdc, BOOL create)
{
    struct memdc *m;
    EnterCriticalSection(&lock);
    for (m = memdcs; m; m = m->next) if (m->hdc == hdc) break;
    if (!m && create && (m = calloc(1, sizeof(*m))))
    {
        m->hdc = hdc;
        m->next = memdcs;
        memdcs = m;
    }
    LeaveCriticalSection(&lock);
    return m;
}

static struct ctx *find_ctx(HGLRC rc)
{
    struct ctx *c;
    EnterCriticalSection(&lock);
    for (c = ctxs; c; c = c->next) if (c->rc == rc) break;
    LeaveCriticalSection(&lock);
    return c;
}

static void add_ctx(HGLRC rc, struct memdc *md)
{
    struct ctx *c = calloc(1, sizeof(*c));
    if (!c) return;
    c->rc = rc;
    c->md = md;
    EnterCriticalSection(&lock);
    c->next = ctxs;
    ctxs = c;
    LeaveCriticalSection(&lock);
}

static void remove_ctx(HGLRC rc)
{
    struct ctx **p, *c;
    EnterCriticalSection(&lock);
    for (p = &ctxs; (c = *p); p = &c->next)
        if (c->rc == rc) { *p = c->next; free(c); break; }
    LeaveCriticalSection(&lock);
}

static struct memdc *current_md(void)
{
    return tls_cur == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue(tls_cur);
}

static void set_current_md(struct memdc *md)
{
    if (tls_cur != TLS_OUT_OF_INDEXES) TlsSetValue(tls_cur, md);
}

/* ---- Performance & Non-Retina 3D Viewport Scaling ---- */
static BOOL fast_finish = TRUE;
static BOOL skip_back_finish;
static BOOL wmgl_coalesce;
static BOOL skip_dup;
static BOOL wmgl_vsync;
static BOOL wmgl_backstage = TRUE;
static BOOL wmgl_remote_poll;
static BOOL colorkey_fix = TRUE;
static BOOL hide_shadows = TRUE;
static BOOL opaque_layered_fast = TRUE;
static BOOL instant_popup = TRUE;
static BOOL readpix_cache = TRUE;
static BOOL mshtml_adj_fix = TRUE;
static BOOL maxframe_fix = TRUE;
static BOOL sizegrip_fix = TRUE;
static BOOL hide_covered = TRUE;
static BOOL tex_seed = TRUE;
static BOOL pbo_read = TRUE;
static BOOL early_present = TRUE;
static BOOL gecko_shortpath = TRUE;
static BOOL fast_appbar = TRUE;
static int fast_hilite = 1;
static BOOL fast_bufregion = TRUE;
static BOOL xtp_fast_panel = TRUE;
static BOOL fast_render_keys = TRUE;
static BOOL fast_drawpix = TRUE;
static BOOL depth_cache = TRUE;
static BOOL depth_copy_fix = TRUE;
static int keep_depth = 1;   /* 2 = also log it */
static BOOL samples_fix = TRUE;
static BOOL new_window_fill = TRUE;
static int keep_frames = 16;
static int wmgl_coalesce_ms = 4;
static volatile LONG perf_front_msg, perf_front_timer;   /* delayed front presents: after the message, by the timer */
static volatile LONGLONG perf_front_wait_qpc, perf_front_wait_max;
static volatile LONG perf_gsp_hits;
static volatile LONG perf_gsp_misses;
static volatile LONG perf_hilite_fast;
static volatile LONG perf_hilite_reuse;
static volatile LONG perf_drawpix_fast;
static volatile LONG perf_depth_hit;
static volatile LONG perf_depth_miss;
static volatile LONG perf_xtp_prev;
static volatile LONG perf_rkey_hit;
static volatile LONG perf_rkey_real;
static int hanglog_ms;
static BOOL debug_layered;
static BOOL lazy_memdc = TRUE;
static BOOL fast_bgr = TRUE;
static BOOL vp_scale_half;
static CRITICAL_SECTION bgr_lock;
static CRITICAL_SECTION gsp_cs;
static CRITICAL_SECTION ulw_lock;
static BYTE *bgr_scratch;
static size_t bgr_scratch_cap;
static BOOL is_wmgl;
static HINSTANCE self_inst;
static int (WINAPI *r_SwapIntervalEXT)(int);
static int (WINAPI *r_GetSwapIntervalEXT)(void);
static BYTE *visual_mod_base;
static BYTE *visual_mod_end;

#ifndef OBJID_WINDOW
#define OBJID_WINDOW 0
#endif
#ifndef WINEVENT_INCONTEXT
#define WINEVENT_INCONTEXT 0x0004
#endif
#ifndef EVENT_OBJECT_CREATE
#define EVENT_OBJECT_CREATE 0x8000
#endif
#ifndef EVENT_OBJECT_DESTROY
#define EVENT_OBJECT_DESTROY 0x8001
#endif
#ifndef EVENT_OBJECT_SHOW
#define EVENT_OBJECT_SHOW 0x8002
#endif
#ifndef EVENT_OBJECT_HIDE
#define EVENT_OBJECT_HIDE 0x8003
#endif
#ifndef EVENT_OBJECT_REORDER
#define EVENT_OBJECT_REORDER 0x8004
#endif
#ifndef EVENT_OBJECT_LOCATIONCHANGE
#define EVENT_OBJECT_LOCATIONCHANGE 0x800B
#endif

static void memdc_mark_dirty(struct memdc *md)
{
    if (!md) return;
    md->gl_dirty = TRUE;
    if (md->scissor_enabled)
    {
        if (!md->dirty_full)
        {
            if (IsRectEmpty(&md->dirty_rect))
                md->dirty_rect = md->scissor_rect;
            else
                UnionRect(&md->dirty_rect, &md->dirty_rect, &md->scissor_rect);
        }
    }
    else
    {
        md->dirty_full = TRUE;
    }
}

static GLenum current_draw_buffer;

static void rpix_mark_draw_dirty(void);
static void rpix_invalidate_tex(GLuint tex);
static void rpix_invalidate_fbo(HGLRC rc, GLuint fbo);
static void rpix_delete_fbo(HGLRC rc, GLuint fbo);
static void rpix_record_fbo_tex(HGLRC rc, GLuint fbo, GLuint tex);
static void rpix_delete_context(HGLRC rc);
static void rpix_invalidate_default_fb(void);

static void check_wmgl_vp(void)
{
    if (!is_wmgl && GetModuleHandleW(L"winemetalgl.dll")) is_wmgl = TRUE;
    if (is_wmgl && vp_scale_half)
    {
        static BOOL warned_vp;
        vp_scale_half = FALSE;
        if (!warned_vp)
        {
            warned_vp = TRUE;
            fprintf(stderr, "memdc_gl: MEMDC_GL_RETINA_VIEWPORT=0 is unsupported on WineMetalGL; using full viewport\n");
            fflush(stderr);
        }
    }
}

static void hook_wmgl_visibility(void);
static void ui_hole_ask(void);

static void detect_wmgl(void)
{
    check_wmgl_vp();
    if (is_wmgl) hook_wmgl_visibility();
    if (is_wmgl) ui_hole_ask();
    if (is_wmgl && !r_SwapIntervalEXT && r_GetProcAddress)
        r_SwapIntervalEXT = (void *)r_GetProcAddress("wglSwapIntervalEXT");
    if (is_wmgl && !r_GetSwapIntervalEXT && r_GetProcAddress)
        r_GetSwapIntervalEXT = (void *)r_GetProcAddress("wglGetSwapIntervalEXT");
}

static BOOL process_exiting(void);
static BOOL (WINAPI *orig_GetClientRect)(HWND, RECT *);

/* ---- WineMetalGL Backstage / Ancestor-Sibling Occlusion Cover ----
 * WineMetalGL's hwnd_placement() only checks direct WS_CHILD windows of the GL HWND and triggers
 * updates via child_window_event() when those direct children show/hide/move. When Solid Edge opens
 * File Backstage, it hides MDIClient and raises a sibling Backstage view in front without generating
 * events on children of Jupiter 3D View. Maintaining disabled MemDcGLCover child HWNDs
 * (without WS_EX_TRANSPARENT, which WineMetalGL 4.9.0+ PR #169 skips when cutting Metal layer holes;
 * cover_proc returns HTTRANSPARENT on WM_NCHITTEST so mouse input passes through)
 * under each GL HWND whenever it is invisible or overlapped by a GW_HWNDPREV ancestor sibling
 * keeps WineMetalGL's Metal layer hidden/masked cleanly. */
#define MAX_WMGL_VIEWS 64
#define MAX_WMGL_COVERS 8

struct wmgl_view
{
    HWND gl_hwnd;
    DWORD tid;
    HDC hdc;
    HGLRC rc;
    HGLRC sync_rc;
    HWND covers[MAX_WMGL_COVERS];
    RECT last_rects[MAX_WMGL_COVERS];
    RECT last_gl_scr;
    RECT last_eff_scr;
    int last_count;
    int last_vis;   /* -1 = unknown, 0 = hidden, 1 = visible */
    BOOL has_last_rect;
    BOOL needs_placement_sync;
    BOOL vsync_disabled;
    volatile LONG covered;   /* other windows cover all of it: WineMetalGL is told that it is hidden */
};

static struct wmgl_view wmgl_views[MAX_WMGL_VIEWS];
static HWINEVENTHOOK wmgl_win_hook;
static DWORD wmgl_hook_tid;
static HWND se_main_root;
#include "ui_trace.h"
#include "ui_idle.h"
#include "ui_tools.h"
#include "ui_bar.h"
#include "ui_hole.h"
#include "ui_echo.h"
#include "ui_panel.h"
#include "ui_post.h"
#include "ui_warm.h"
#include "ui_ole.h"
#include "ui_suggest.h"
#include "ui_web.h"
#include "ui_pad.h"
#include "ui_trace_calls.h"
#include "gl_thread.h"
static LONG in_cover_update;
static UINT_PTR wmgl_deferred_timer_id;
static volatile LONG wmgl_covers_dirty;
static int wmgl_settle_stage;
static BOOL wmgl_need_forget_sweep;
static HWND wmgl_sweep_wnd;
static HDC wmgl_sweep_dc;
static HGLRC wmgl_sweep_rc;
static UINT_PTR wmgl_remote_settle_timer_id;
static int wmgl_remote_settle_stage;

#define MAX_REMOTE_CHILDREN 16
struct remote_child
{
    HWND hwnd;
    BOOL forced_hidden;
};
static struct remote_child remote_children[MAX_REMOTE_CHILDREN];
static DWORD last_remote_scan_tick;

static BOOL is_wmgl_cover_hwnd(HWND hwnd);
static void CALLBACK wmgl_cover_winevent(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                         LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);
static void wmgl_sync_remote_children(HWND any_hwnd, BOOL force_scan);
static void wmgl_schedule_remote_settle(void);
static void CALLBACK wmgl_remote_poll_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time);
static UINT_PTR wmgl_remote_poll_timer_id;

static BOOL CALLBACK find_root_enum_cb(HWND hwnd, LPARAM lp)
{
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) || !(style & WS_VISIBLE)) return TRUE;
    if ((style & WS_CAPTION) == WS_CAPTION)
    {
        *(HWND *)lp = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_main_root_hwnd(HWND hint)
{
    int i;
    if (hint && IsWindow(hint))
    {
        HWND r = GetAncestor(hint, GA_ROOT);
        if (r && IsWindow(r) && !(GetWindowLongPtrW(r, GWL_STYLE) & WS_CHILD))
        {
            DWORD rpid = 0;
            GetWindowThreadProcessId(r, &rpid);
            if (rpid == GetCurrentProcessId() && (GetWindowLongPtrW(r, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
            {
                se_main_root = r;
                return r;
            }
        }
    }
    if (se_main_root && IsWindow(se_main_root)) return se_main_root;
    se_main_root = NULL;
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd && IsWindow(wmgl_views[i].gl_hwnd))
        {
            HWND r = GetAncestor(wmgl_views[i].gl_hwnd, GA_ROOT);
            if (r && IsWindow(r)) { se_main_root = r; return r; }
        }
    }
    {
        HWND found = NULL;
        EnumThreadWindows(GetCurrentThreadId(), find_root_enum_cb, (LPARAM)&found);
        if (found) { se_main_root = found; return found; }
    }
    return NULL;
}

static void ensure_wmgl_win_hook(HWND hint)
{
    HWND root;
    DWORD cur_tid, root_tid;
    BOOL need_sync = FALSE;
    HWINEVENTHOOK created = NULL;
    if (!wmgl_backstage || process_exiting()) return;
    cur_tid = GetCurrentThreadId();
    root = find_main_root_hwnd(hint);
    if (!root) return;
    root_tid = GetWindowThreadProcessId(root, NULL);
    if (!root_tid || root_tid != cur_tid) return;
    EnterCriticalSection(&lock);
    if (wmgl_win_hook)
    {
        LeaveCriticalSection(&lock);
        return;
    }
    LeaveCriticalSection(&lock);
    created = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE,
                              self_inst ? self_inst : GetModuleHandleW(NULL),
                              wmgl_cover_winevent, GetCurrentProcessId(), 0,
                              WINEVENT_INCONTEXT);
    if (!created) return;
    EnterCriticalSection(&lock);
    if (!wmgl_win_hook)
    {
        wmgl_win_hook = created;
        wmgl_hook_tid = cur_tid;
        created = NULL;
        need_sync = TRUE;
        TRACE("wmgl SetWinEventHook -> %p (tid=%lu, root=%p)\n",
              (void *)wmgl_win_hook, (unsigned long)cur_tid, root);
    }
    LeaveCriticalSection(&lock);
    if (created) UnhookWinEvent(created);
    if (need_sync)
    {
        wmgl_sync_remote_children(root, TRUE);
        wmgl_schedule_remote_settle();
        if (wmgl_remote_poll && !wmgl_remote_poll_timer_id)
            wmgl_remote_poll_timer_id = SetTimer(NULL, 0, 250, wmgl_remote_poll_timer);
    }
}

static BOOL CALLBACK enum_remote_child_cb(HWND child, LPARAM lp)
{
    DWORD cpid = 0, ppid = 0;
    HWND par;
    int i, free_slot = -1;
    GetWindowThreadProcessId(child, &cpid);
    if (!cpid || cpid == (DWORD)lp) return TRUE;
    /* Only track outer cross-process child roots whose parent is in our process (skip inner Chrome_ subwindows). */
    par = GetAncestor(child, GA_PARENT);
    if (par)
    {
        GetWindowThreadProcessId(par, &ppid);
        if (ppid == cpid) return TRUE;
    }
    for (i = 0; i < MAX_REMOTE_CHILDREN; i++)
    {
        if (remote_children[i].hwnd == child) return TRUE;
        if (free_slot < 0 && (!remote_children[i].hwnd || !IsWindow(remote_children[i].hwnd)))
            free_slot = i;
    }
    if (free_slot >= 0)
    {
        remote_children[free_slot].hwnd = child;
        remote_children[free_slot].forced_hidden = FALSE;
        TRACE("wmgl tracking remote child %p (pid=%lu, parent=%p)\n", child, (unsigned long)cpid, par);
    }
    return TRUE;
}

static BOOL remote_host_should_show(HWND host_par, HWND root)
{
    RECT hr, hscr, rcr, rscr;
    HWND anc, sib;
    DWORD my_pid = GetCurrentProcessId();
    int hw, hh;
    int64_t host_area;

    if (!host_par || !IsWindow(host_par) || !IsWindowVisible(host_par)) return FALSE;
    if (root && IsIconic(root)) return FALSE;
    if (!GetClientRect(host_par, &hr)) return FALSE;
    hw = hr.right - hr.left;
    hh = hr.bottom - hr.top;
    if (hw <= 4 || hh <= 4) return FALSE;

    hscr = hr;
    MapWindowPoints(host_par, NULL, (POINT *)&hscr, 2);
    if (root && GetClientRect(root, &rcr))
    {
        RECT inter;
        rscr = rcr;
        MapWindowPoints(root, NULL, (POINT *)&rscr, 2);
        if (!IntersectRect(&inter, &hscr, &rscr) ||
            (inter.right - inter.left) <= 4 || (inter.bottom - inter.top) <= 4)
            return FALSE;
    }

    host_area = (int64_t)hw * (int64_t)hh;
    for (anc = host_par; anc && anc != root; anc = GetAncestor(anc, GA_PARENT))
    {
        for (sib = GetWindow(anc, GW_HWNDPREV); sib; sib = GetWindow(sib, GW_HWNDPREV))
        {
            DWORD spid = 0;
            RECT sr, inter;
            int iw, ih;
            if (is_wmgl_cover_hwnd(sib)) continue;
            GetWindowThreadProcessId(sib, &spid);
            if (spid != my_pid) continue;
            if (!IsWindowVisible(sib)) continue;
            if (GetWindowLongPtrW(sib, GWL_EXSTYLE) & WS_EX_TRANSPARENT) continue;
            if (!GetWindowRect(sib, &sr)) continue;
            if (!IntersectRect(&inter, &sr, &hscr)) continue;
            iw = inter.right - inter.left;
            ih = inter.bottom - inter.top;
            if (iw > 0 && ih > 0 && (int64_t)iw * (int64_t)ih * 2 >= host_area)
                return FALSE;
        }
    }
    return TRUE;
}

static BOOL CALLBACK sync_remote_desc_cb(HWND child, LPARAM lp)
{
    BOOL hide = (lp != 0);
    if (hide)
    {
        if (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)
        {
            ShowWindowAsync(child, SW_HIDE);
            SetWindowPos(child, NULL, -32000, -32000, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW |
                         SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
        }
    }
    else
    {
        if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE))
        {
            SetWindowPos(child, NULL, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW |
                         SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
            ShowWindowAsync(child, SW_SHOWNA);
        }
    }
    return TRUE;
}

static BOOL CALLBACK has_visible_desc_cb(HWND child, LPARAM lp)
{
    if (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)
    {
        *(BOOL *)lp = TRUE;
        return FALSE;
    }
    return TRUE;
}

static void wmgl_sync_remote_children(HWND any_hwnd, BOOL force_scan)
{
    HWND root = find_main_root_hwnd(any_hwnd);
    DWORD now = GetTickCount();
    DWORD my_pid = GetCurrentProcessId();
    BOOL hid_any = FALSE;
    RECT dirty_union;
    BOOL have_dirty_rect = FALSE;
    int i;

    SetRectEmpty(&dirty_union);
    if (!wmgl_backstage || process_exiting()) return;
    if (in_cover_update)
    {
        InterlockedExchange(&wmgl_covers_dirty, 1);
        wmgl_schedule_remote_settle();
        return;
    }
    in_cover_update++;
    if (root && (force_scan || (now - last_remote_scan_tick) >= 250))
    {
        last_remote_scan_tick = now;
        if (perf || perf_ui) InterlockedIncrement(&perf_remote_scans);
        EnumChildWindows(root, enum_remote_child_cb, (LPARAM)my_pid);
    }
    for (i = 0; i < MAX_REMOTE_CHILDREN; i++)
    {
        struct remote_child *rc = &remote_children[i];
        HWND host_par;
        BOOL should_show, child_vis, desc_vis = FALSE;
        if (!rc->hwnd) continue;
        if (!IsWindow(rc->hwnd))
        {
            rc->hwnd = NULL;
            rc->forced_hidden = FALSE;
            continue;
        }
        host_par = GetAncestor(rc->hwnd, GA_PARENT);
        while (host_par && host_par != root)
        {
            DWORD hpid = 0;
            GetWindowThreadProcessId(host_par, &hpid);
            if (hpid == my_pid) break;
            host_par = GetAncestor(host_par, GA_PARENT);
        }
        should_show = remote_host_should_show(host_par, root);
        child_vis = (GetWindowLongPtrW(rc->hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
        if (!should_show && !child_vis && !rc->forced_hidden)
            EnumChildWindows(rc->hwnd, has_visible_desc_cb, (LPARAM)&desc_vis);
        if (!should_show && (child_vis || desc_vis || !rc->forced_hidden))
        {
            BOOL newly_hidden = !rc->forced_hidden;
            HRGN empty_rgn = CreateRectRgn(0, 0, 0, 0);
            if (newly_hidden && host_par && root && IsWindow(host_par))
            {
                RECT hr;
                if (GetWindowRect(host_par, &hr))
                {
                    MapWindowPoints(NULL, root, (POINT *)&hr, 2);
                    if (!IsRectEmpty(&hr))
                    {
                        if (!have_dirty_rect) { dirty_union = hr; have_dirty_rect = TRUE; }
                        else UnionRect(&dirty_union, &dirty_union, &hr);
                    }
                }
            }
            rc->forced_hidden = TRUE;
            if (empty_rgn && !SetWindowRgn(rc->hwnd, empty_rgn, FALSE))
                DeleteObject(empty_rgn);
            EnumChildWindows(rc->hwnd, sync_remote_desc_cb, 1);
            ShowWindowAsync(rc->hwnd, SW_HIDE);
            SetWindowPos(rc->hwnd, NULL, -32000, -32000, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW |
                         SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
            if (newly_hidden) hid_any = TRUE;
            TRACE("wmgl remote child %p hidden (host %p occluded/invisible)\n", rc->hwnd, host_par);
        }
        else if (should_show && rc->forced_hidden)
        {
            rc->forced_hidden = FALSE;
            SetWindowRgn(rc->hwnd, NULL, TRUE);
            SetWindowPos(rc->hwnd, NULL, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW |
                         SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
            ShowWindowAsync(rc->hwnd, SW_SHOWNA);
            EnumChildWindows(rc->hwnd, sync_remote_desc_cb, 0);
            RedrawWindow(rc->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            TRACE("wmgl remote child %p restored (host %p visible)\n", rc->hwnd, host_par);
        }
    }
    if (hid_any && root && IsWindow(root))
    {
        RedrawWindow(root, have_dirty_rect ? &dirty_union : NULL, NULL,
                     RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    in_cover_update--;
}

static void CALLBACK wmgl_remote_settle_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)hwnd; (void)msg; (void)time;
    KillTimer(NULL, id);
    if (wmgl_remote_settle_timer_id == id) wmgl_remote_settle_timer_id = 0;
    wmgl_remote_settle_stage = 0;
    if (!wmgl_backstage || process_exiting()) return;
    wmgl_sync_remote_children(NULL, TRUE);
}

static void wmgl_schedule_remote_settle(void)
{
    if (!wmgl_backstage || process_exiting()) return;
    if (wmgl_remote_settle_timer_id) return;
    wmgl_remote_settle_stage = 1;
    wmgl_remote_settle_timer_id = SetTimer(NULL, 0, 25, wmgl_remote_settle_timer);
}

static void CALLBACK wmgl_remote_poll_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)hwnd; (void)msg; (void)time;
    if (!wmgl_backstage || !wmgl_remote_poll || process_exiting())
    {
        KillTimer(NULL, id);
        if (wmgl_remote_poll_timer_id == id) wmgl_remote_poll_timer_id = 0;
        return;
    }
    wmgl_sync_remote_children(NULL, TRUE);
}

static int default_format(HDC hdc);
static ATOM helper_class(void);

static void wmgl_force_placement_sync(struct wmgl_view *v)
{
    HGLRC old_rc, used_rc = NULL;
    HDC old_dc, dc, release_dc = NULL;
    struct memdc *old_md;
    BOOL ok = FALSE;

    if (process_exiting() || !v->gl_hwnd || !IsWindow(v->gl_hwnd)) return;

    old_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
    old_dc = r_GetCurrentDC ? r_GetCurrentDC() : NULL;
    old_md = current_md();
    dc = (v->hdc && WindowFromDC(v->hdc) == v->gl_hwnd) ? v->hdc : NULL;
    if (!dc) { dc = GetDC(v->gl_hwnd); release_dc = dc; }
    if (!dc) return;

    if (v->rc)
    {
        if (r_MakeCurrent(dc, v->rc))
        {
            ok = TRUE;
            used_rc = v->rc;
        }
        else
            v->rc = NULL;
    }
    if (!ok)
    {
        if (!v->sync_rc && r_CreateContext) v->sync_rc = r_CreateContext(dc);
        if (v->sync_rc && r_MakeCurrent(dc, v->sync_rc))
        {
            ok = TRUE;
            used_rc = v->sync_rc;
        }
    }

    if (ok)
    {
        HDC want_dc = old_md ? old_md->wdc : old_dc;
        if (old_rc != used_rc || want_dc != dc)
        {
            r_MakeCurrent(old_rc ? want_dc : NULL, old_rc);
            set_current_md(old_md);
        }
    }
    if (release_dc) ReleaseDC(v->gl_hwnd, release_dc);
    TRACE("wmgl placement sync %p (vis=%d) -> %s\n", v->gl_hwnd, IsWindowVisible(v->gl_hwnd), ok ? "OK" : "FAIL");
}

static void wmgl_trigger_forget_sweep(void)
{
    int i;
    if (process_exiting() || !is_wmgl || !r_MakeCurrent) return;

    if (r_GetCurrentContext && r_GetCurrentDC)
    {
        HGLRC cur_rc = r_GetCurrentContext();
        HDC cur_dc = r_GetCurrentDC();
        if (cur_rc && cur_dc)
        {
            r_MakeCurrent(cur_dc, cur_rc);
            return;
        }
    }

    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd && IsWindow(wmgl_views[i].gl_hwnd) &&
            wmgl_views[i].tid == GetCurrentThreadId())
        {
            wmgl_force_placement_sync(&wmgl_views[i]);
            return;
        }
    }

    if (!wmgl_sweep_wnd || !IsWindow(wmgl_sweep_wnd))
    {
        int fmt;
        PIXELFORMATDESCRIPTOR pfd;
        if (!helper_class()) return;
        wmgl_sweep_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                         L"MemDcGLHelper", L"", WS_POPUP,
                                         -32000, -32000, 1, 1,
                                         NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!wmgl_sweep_wnd) return;
        wmgl_sweep_dc = GetDC(wmgl_sweep_wnd);
        if (!wmgl_sweep_dc) return;
        fmt = default_format(wmgl_sweep_dc);
        memset(&pfd, 0, sizeof(pfd));
        if (fmt <= 0 || !r_DescribePixelFormat || !r_SetPixelFormat || !r_CreateContext) return;
        r_DescribePixelFormat(wmgl_sweep_dc, fmt, sizeof(pfd), &pfd);
        if (!r_SetPixelFormat(wmgl_sweep_dc, fmt, &pfd)) return;
        wmgl_sweep_rc = r_CreateContext(wmgl_sweep_dc);
    }
    if (wmgl_sweep_dc && wmgl_sweep_rc)
    {
        if (r_MakeCurrent(wmgl_sweep_dc, wmgl_sweep_rc))
            r_MakeCurrent(NULL, NULL);
    }
}

static LRESULT CALLBACK cover_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static ATOM cover_class(void)
{
    static ATOM atom;
    if (!atom)
    {
        WNDCLASSW wc = { 0 };
        wc.lpfnWndProc = cover_proc;
        wc.hInstance = self_inst ? self_inst : GetModuleHandleW(NULL);
        wc.lpszClassName = L"MemDcGLCover";
        atom = RegisterClassW(&wc);
    }
    return atom;
}

/* WineMetalGL cuts a new cover out of a Metal layer only after 250 ms (HOLE_DELAY_MS in its unix_window.m), so the
 * document that was just left stayed on top of the new one that long. A window that is not visible is hidden at
 * once. This replaces IsWindowVisible in winemetalgl.dll's import table only. */
static BOOL (WINAPI *orig_wmgl_IsWindowVisible)(HWND);
static BOOL WINAPI wmgl_IsWindowVisible(HWND hwnd)
{
    int i;
    if (!orig_wmgl_IsWindowVisible(hwnd)) return FALSE;
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
        if (wmgl_views[i].gl_hwnd == hwnd) return !wmgl_views[i].covered;
    return TRUE;
}

static void hook_wmgl_visibility(void)
{
    static BOOL done;
    BYTE *b = (BYTE *)GetModuleHandleW(L"winemetalgl.dll");
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (done || !hide_covered || !wmgl_backstage || !b) return;
    done = TRUE;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((const char *)(b + imp->Name), "user32.dll") || !imp->OriginalFirstThunk) continue;
        name = (IMAGE_THUNK_DATA *)(b + imp->OriginalFirstThunk);
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            DWORD prot;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name, "IsWindowVisible"))
                continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &prot)) return;
            orig_wmgl_IsWindowVisible = (void *)iat->u1.Function;
            iat->u1.Function = (ULONG_PTR)wmgl_IsWindowVisible;
            VirtualProtect(&iat->u1.Function, sizeof(void *), prot, &prot);
            TRACE("redirected winemetalgl!IsWindowVisible\n");
            return;
        }
    }
}

static BOOL is_wmgl_cover_hwnd(HWND hwnd)
{
    int i, j;
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (!wmgl_views[i].gl_hwnd) continue;
        for (j = 0; j < MAX_WMGL_COVERS; j++)
            if (wmgl_views[i].covers[j] == hwnd) return TRUE;
    }
    return FALSE;
}

static void ui_hole_ask(void) { ui_hole_try(); }

static BOOL is_tracked_gl_hwnd(HWND hwnd)
{
    int i;
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
        if (wmgl_views[i].gl_hwnd == hwnd) return TRUE;
    return FALSE;
}

/* a window inside a box over a 3D view, or the box */
static BOOL is_in_view_box(HWND hwnd)
{
    int depth;
    for (depth = 0; hwnd && depth < 6; depth++)
    {
        HWND parent = GetAncestor(hwnd, GA_PARENT);
        if (parent && is_tracked_gl_hwnd(parent)) return !is_wmgl_cover_hwnd(hwnd) && !is_tracked_gl_hwnd(hwnd);
        hwnd = parent;
    }
    return FALSE;
}

static void wmgl_update_view_covers(struct wmgl_view *v, HWND hiding_hwnd, BOOL defer_sync);
static void CALLBACK wmgl_deferred_sync_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time);

static void wmgl_arm_settle_timer(void)
{
    if (!wmgl_backstage || process_exiting()) return;
    if (wmgl_hook_tid && GetCurrentThreadId() != wmgl_hook_tid) return;
    if (wmgl_deferred_timer_id && wmgl_settle_stage > 0)
    {
        KillTimer(NULL, wmgl_deferred_timer_id);
        wmgl_deferred_timer_id = 0;
    }
    wmgl_settle_stage = 0;
    if (!wmgl_deferred_timer_id)
        wmgl_deferred_timer_id = SetTimer(NULL, 0, 16, wmgl_deferred_sync_timer);
}

static void CALLBACK wmgl_deferred_sync_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    DWORD cur_tid;
    int i;
    BOOL did_any_sync = FALSE, have_live_view = FALSE;
    (void)hwnd; (void)msg; (void)time;

    KillTimer(NULL, id);
    if (wmgl_deferred_timer_id == id) wmgl_deferred_timer_id = 0;
    if (process_exiting()) return;
    if (in_cover_update)
    {
        InterlockedExchange(&wmgl_covers_dirty, 1);
        wmgl_arm_settle_timer();
        return;
    }

    InterlockedExchange(&wmgl_covers_dirty, 0);
    cur_tid = GetCurrentThreadId();
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd && wmgl_views[i].tid == cur_tid)
        {
            have_live_view = TRUE;
            wmgl_update_view_covers(&wmgl_views[i], NULL, FALSE);
            if (wmgl_views[i].needs_placement_sync)
            {
                if (InterlockedCompareExchange(&in_cover_update, 1, 0) == 0)
                {
                    wmgl_views[i].needs_placement_sync = FALSE;
                    wmgl_force_placement_sync(&wmgl_views[i]);
                    did_any_sync = TRUE;
                    InterlockedExchange(&in_cover_update, 0);
                }
                else
                {
                    InterlockedExchange(&wmgl_covers_dirty, 1);
                }
            }
        }
    }
    if (wmgl_need_forget_sweep)
    {
        wmgl_need_forget_sweep = FALSE;
        if (!did_any_sync && InterlockedCompareExchange(&in_cover_update, 1, 0) == 0)
        {
            wmgl_trigger_forget_sweep();
            InterlockedExchange(&in_cover_update, 0);
        }
    }
    wmgl_sync_remote_children(NULL, FALSE);

    if (InterlockedExchange(&wmgl_covers_dirty, 0))
    {
        wmgl_arm_settle_timer();
    }
    else if (have_live_view && wmgl_settle_stage < 2)
    {
        static const UINT delays[2] = { 80, 260 };
        UINT delay = delays[wmgl_settle_stage];
        wmgl_settle_stage++;
        if (!wmgl_deferred_timer_id)
            wmgl_deferred_timer_id = SetTimer(NULL, 0, delay, wmgl_deferred_sync_timer);
    }
}

static void wmgl_reconcile_active_view(int active_slot, DWORD cur_tid)
{
    int i;
    wmgl_update_view_covers(&wmgl_views[active_slot], NULL, FALSE);
    if (wmgl_views[active_slot].last_count == 0)
    {
        for (i = 0; i < MAX_WMGL_VIEWS; i++)
        {
            if (i != active_slot && wmgl_views[i].gl_hwnd && wmgl_views[i].tid == cur_tid)
                wmgl_update_view_covers(&wmgl_views[i], NULL, FALSE);
        }
        wmgl_arm_settle_timer();
    }
}

static void wmgl_reconcile_active_hwnd(HWND hwnd)
{
    DWORD cur_tid;
    int i;
    if (!hwnd || !wmgl_backstage || process_exiting()) return;
    cur_tid = GetCurrentThreadId();
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd == hwnd)
        {
            if (wmgl_views[i].last_count > 0 && wmgl_views[i].tid == cur_tid)
                wmgl_reconcile_active_view(i, cur_tid);
            return;
        }
    }
}

static void wmgl_update_view_covers(struct wmgl_view *v, HWND hiding_hwnd, BOOL defer_sync)
{
    RECT cl, gl_scr, eff_scr, rects[MAX_WMGL_COVERS];
    int n_rects = 0, i, vis;
    BOOL geom_changed, covers_stale = FALSE, synced = FALSE;
    HWND root, anc, sib;
    BOOL covered = FALSE, notify_covered = FALSE;
    (void)defer_sync;

    if (process_exiting() || !v->gl_hwnd || v->tid != GetCurrentThreadId()) return;
    if (!IsWindow(v->gl_hwnd))
    {
        if (v->sync_rc && r_DeleteContext) r_DeleteContext(v->sync_rc);
        memset(v, 0, sizeof(*v));
        v->last_vis = -1;
        wmgl_need_forget_sweep = TRUE;
        wmgl_arm_settle_timer();
        return;
    }

    if (!(orig_GetClientRect ? orig_GetClientRect(v->gl_hwnd, &cl) : GetClientRect(v->gl_hwnd, &cl)))
        return;

    vis = IsWindowVisible(v->gl_hwnd) ? 1 : 0;
    if (hiding_hwnd && (hiding_hwnd == v->gl_hwnd || IsChild(hiding_hwnd, v->gl_hwnd)) && vis == 1)
    {
        wmgl_arm_settle_timer();
    }

    gl_scr = cl;
    MapWindowPoints(v->gl_hwnd, NULL, (POINT *)&gl_scr, 2);
    root = GetAncestor(v->gl_hwnd, GA_ROOT);
    if (!vis || cl.right <= 0 || cl.bottom <= 0)
    {
        SetRectEmpty(&eff_scr);
    }
    else
    {
        eff_scr = gl_scr;
        if (v->gl_hwnd != root)
        {
            for (anc = GetAncestor(v->gl_hwnd, GA_PARENT); anc; anc = (anc == root) ? NULL : GetAncestor(anc, GA_PARENT))
            {
                RECT acl;
                if (orig_GetClientRect ? orig_GetClientRect(anc, &acl) : GetClientRect(anc, &acl))
                {
                    MapWindowPoints(anc, NULL, (POINT *)&acl, 2);
                    IntersectRect(&eff_scr, &eff_scr, &acl);
                }
            }
        }
    }

    geom_changed = v->has_last_rect &&
                   (memcmp(&gl_scr, &v->last_gl_scr, sizeof(RECT)) != 0 ||
                    memcmp(&eff_scr, &v->last_eff_scr, sizeof(RECT)) != 0);
    v->last_gl_scr = gl_scr;
    v->last_eff_scr = eff_scr;
    v->has_last_rect = TRUE;

    if (vis && cl.right > 0 && cl.bottom > 0 && !IsRectEmpty(&eff_scr))
    {
        HRGN occ_rgn = CreateRectRgn(0, 0, 0, 0);
        if (occ_rgn)
        {
            int existing_holes = 0, budget;
            HWND ch;
            for (anc = v->gl_hwnd; anc && anc != root; anc = GetAncestor(anc, GA_PARENT))
            {
                for (sib = GetWindow(anc, GW_HWNDPREV); sib; sib = GetWindow(sib, GW_HWNDPREV))
                {
                    RECT sr, inter;
                    HRGN tmp;
                    if (is_wmgl_cover_hwnd(sib)) continue;
                    if (hiding_hwnd && (sib == hiding_hwnd || IsChild(hiding_hwnd, sib))) continue;
                    if (!(GetWindowLongPtrW(sib, GWL_STYLE) & WS_VISIBLE)) continue;
                    if (!IsWindowVisible(sib)) continue;
                    if (GetWindowLongPtrW(sib, GWL_EXSTYLE) & WS_EX_TRANSPARENT) continue;
                    if (!GetWindowRect(sib, &sr)) continue;
                    if (!IntersectRect(&inter, &sr, &gl_scr)) continue;
                    if (inter.right <= inter.left || inter.bottom <= inter.top) continue;
                    MapWindowPoints(NULL, v->gl_hwnd, (POINT *)&inter, 2);
                    if (!IntersectRect(&inter, &inter, &cl)) continue;
                    if (inter.right <= inter.left || inter.bottom <= inter.top) continue;
                    tmp = CreateRectRgnIndirect(&inter);
                    if (tmp)
                    {
                        CombineRgn(occ_rgn, occ_rgn, tmp, RGN_OR);
                        DeleteObject(tmp);
                    }
                }
            }

            if (hide_covered)
            {
                RECT vr = eff_scr;
                HRGN rest;
                MapWindowPoints(NULL, v->gl_hwnd, (POINT *)&vr, 2);
                if ((rest = CreateRectRgnIndirect(&vr)))
                {
                    covered = CombineRgn(rest, rest, occ_rgn, RGN_DIFF) == NULLREGION;
                    DeleteObject(rest);
                }
            }

            /* Subtract real direct visible non-tracked non-WS_EX_TRANSPARENT child HWNDs of
             * v->gl_hwnd (matching WineMetalGL winemetalgl.c) so MemDcGLCover holes never
             * overlap them under kCAFillRuleEvenOdd. */
            for (ch = GetWindow(v->gl_hwnd, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT))
            {
                RECT cr, ci;
                if (is_wmgl_cover_hwnd(ch) || is_tracked_gl_hwnd(ch)) continue;
                if (hiding_hwnd && (ch == hiding_hwnd || IsChild(hiding_hwnd, ch))) continue;
                if (!IsWindowVisible(ch)) continue;
                if (GetWindowLongPtrW(ch, GWL_EXSTYLE) & WS_EX_TRANSPARENT) continue;
                if (!GetWindowRect(ch, &cr)) continue;
                if (!IntersectRect(&ci, &cr, &gl_scr)) continue;
                if (ci.right <= ci.left || ci.bottom <= ci.top) continue;
                existing_holes++;
                MapWindowPoints(NULL, v->gl_hwnd, (POINT *)&ci, 2);
                if (IntersectRect(&ci, &ci, &cl))
                {
                    HRGN crgn = CreateRectRgnIndirect(&ci);
                    if (crgn)
                    {
                        CombineRgn(occ_rgn, occ_rgn, crgn, RGN_DIFF);
                        DeleteObject(crgn);
                    }
                }
            }

            budget = MAX_WMGL_COVERS - existing_holes;
            if (budget < 0) budget = 0;
            if (budget > 0)
            {
                DWORD rd_sz = GetRegionData(occ_rgn, 0, NULL);
                BYTE rd_stack[sizeof(RGNDATAHEADER) + 32 * sizeof(RECT)];
                RGNDATA *rd = NULL;
                BOOL rd_heap = FALSE;
                if (rd_sz >= sizeof(RGNDATAHEADER))
                {
                    if (rd_sz <= sizeof(rd_stack))
                        rd = (RGNDATA *)rd_stack;
                    else
                    {
                        rd = (RGNDATA *)malloc(rd_sz);
                        rd_heap = (rd != NULL);
                    }
                    if (rd && GetRegionData(occ_rgn, rd_sz, rd) == rd_sz && rd->rdh.nCount > 0)
                    {
                        int cnt = (int)rd->rdh.nCount;
                        const RECT *src = (const RECT *)rd->Buffer;
                        if (cnt <= budget)
                        {
                            memcpy(rects, src, (size_t)cnt * sizeof(RECT));
                            n_rects = cnt;
                        }
                        else
                        {
                            int k, m, min_idx;
                            int64_t areas[MAX_WMGL_COVERS];
                            for (k = 0; k < cnt; k++)
                            {
                                int64_t a = (int64_t)(src[k].right - src[k].left) *
                                            (int64_t)(src[k].bottom - src[k].top);
                                if (n_rects < budget)
                                {
                                    rects[n_rects] = src[k];
                                    areas[n_rects] = a;
                                    n_rects++;
                                }
                                else
                                {
                                    min_idx = 0;
                                    for (m = 1; m < budget; m++)
                                        if (areas[m] < areas[min_idx]) min_idx = m;
                                    if (a > areas[min_idx])
                                    {
                                        rects[min_idx] = src[k];
                                        areas[min_idx] = a;
                                    }
                                }
                            }
                            for (k = 0; k < n_rects - 1; k++)
                            {
                                for (m = k + 1; m < n_rects; m++)
                                {
                                    if (rects[m].top < rects[k].top ||
                                        (rects[m].top == rects[k].top && rects[m].left < rects[k].left))
                                    {
                                        RECT tmp_r = rects[k];
                                        rects[k] = rects[m];
                                        rects[m] = tmp_r;
                                    }
                                }
                            }
                        }
                    }
                    if (rd_heap) free(rd);
                }
            }
            DeleteObject(occ_rgn);
        }
    }

    /* Set before the covers move: their window events make WineMetalGL ask for the visibility again. */
    if (InterlockedExchange(&v->covered, covered) != covered)
    {
        notify_covered = TRUE;
        TRACE("wmgl view %p %s\n", v->gl_hwnd, covered ? "covered -> hidden" : "uncovered -> shown");
    }

    for (i = 0; i < n_rects; i++)
    {
        if (!v->covers[i] || !IsWindow(v->covers[i]) || !IsWindowVisible(v->covers[i]))
        {
            covers_stale = TRUE;
            break;
        }
    }

    if (covers_stale || n_rects != v->last_count ||
        (n_rects > 0 && memcmp(rects, v->last_rects, (size_t)n_rects * sizeof(RECT)) != 0))
    {
        if (InterlockedCompareExchange(&in_cover_update, 1, 0) == 0)
        {
            if (cover_class())
            {
                HINSTANCE hi = self_inst ? self_inst : GetModuleHandleW(NULL);
                /* Hide unused covers and collapse them to 0x0 before creating/moving/showing new ones
                 * so WineMetalGL never sees a transient overlap or stale cover geometry. */
                for (i = n_rects; i < MAX_WMGL_COVERS; i++)
                {
                    if (v->covers[i] && IsWindow(v->covers[i]))
                    {
                        RECT cr = { 0 };
                        if (IsWindowVisible(v->covers[i]) ||
                            (GetWindowRect(v->covers[i], &cr) && (cr.right > cr.left || cr.bottom > cr.top)))
                        {
                            SetWindowPos(v->covers[i], NULL, 0, 0, 0, 0,
                                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
                        }
                    }
                }
                for (i = 0; i < n_rects; i++)
                {
                    if (!v->covers[i] || !IsWindow(v->covers[i]))
                    {
                        v->covers[i] = CreateWindowExW(WS_EX_NOACTIVATE,
                                                       L"MemDcGLCover", L"", WS_CHILD | WS_DISABLED,
                                                       0, 0, 0, 0, v->gl_hwnd, NULL, hi, NULL);
                    }
                    if (v->covers[i])
                    {
                        SetWindowPos(v->covers[i], HWND_TOP,
                                     rects[i].left, rects[i].top,
                                     rects[i].right - rects[i].left, rects[i].bottom - rects[i].top,
                                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    }
                }
                v->last_count = n_rects;
                if (n_rects > 0) memcpy(v->last_rects, rects, (size_t)n_rects * sizeof(RECT));
                TRACE("wmgl cover %p: %d rect(s)%s\n", v->gl_hwnd, n_rects,
                      n_rects ? "" : " (uncovered)");
                if (vis == 1)
                {
                    v->last_vis = vis;
                    v->needs_placement_sync = TRUE;
                    wmgl_arm_settle_timer();
                    synced = TRUE;
                }
            }
            InterlockedExchange(&in_cover_update, 0);
        }
        else
        {
            InterlockedExchange(&wmgl_covers_dirty, 1);
            wmgl_arm_settle_timer();
        }
    }

    /* A child window event is all WineMetalGL needs to place the view again, without changing contexts. */
    if (notify_covered)
    {
        if (v->covers[0] && IsWindow(v->covers[0]))
            NotifyWinEvent(EVENT_OBJECT_LOCATIONCHANGE, v->covers[0], OBJID_WINDOW, 0);
        else
        {
            v->needs_placement_sync = TRUE;
            wmgl_arm_settle_timer();
        }
    }

    if (!synced && vis != v->last_vis)
    {
        if (InterlockedCompareExchange(&in_cover_update, 1, 0) == 0)
        {
            v->last_vis = vis;
            if (vis == 0)
            {
                v->needs_placement_sync = FALSE;
                wmgl_force_placement_sync(v);
            }
            else
            {
                v->needs_placement_sync = TRUE;
                wmgl_arm_settle_timer();
            }
            InterlockedExchange(&in_cover_update, 0);
        }
        else
        {
            InterlockedExchange(&wmgl_covers_dirty, 1);
            wmgl_arm_settle_timer();
        }
    }

    if (!synced && geom_changed)
    {
        v->needs_placement_sync = TRUE;
        wmgl_arm_settle_timer();
    }
}

#define MAX_CK_WNDS 64
struct se_ck_wnd
{
    HWND hwnd;
    WNDPROC orig_proc;
    COLORREF crKey;
    HDC dib_dc;
    HBITMAP dib_bm;
    HBITMAP dib_old;
    void *dib_bits;
    int dib_w;
    int dib_h;
    uint64_t last_rgn_hash;
    ULONGLONG last_scan_tick;
    BOOL has_rgn;
    BOOL has_pixel_rgn;
    BOOL in_paint;
    BOOL in_print;
};
static struct se_ck_wnd se_ck_wnds[MAX_CK_WNDS];
static HDC ulw_dc;
static HBITMAP ulw_bm, ulw_old;
static void *ulw_bits;
static int ulw_w, ulw_h;
static BOOL (WINAPI *r_SetLayeredWindowAttributes)(HWND, COLORREF, BYTE, DWORD);
static BOOL (WINAPI *r_UpdateLayeredWindow)(HWND, HDC, POINT *, SIZE *, HDC, POINT *, COLORREF, BLENDFUNCTION *, DWORD);
static BOOL (WINAPI *r_NtUserSetLayeredWindowAttributes)(HWND, COLORREF, BYTE, DWORD);
static BOOL (WINAPI *r_NtUserUpdateLayeredWindow)(HWND, HDC, const POINT *, const SIZE *, HDC, const POINT *, COLORREF, const BLENDFUNCTION *, DWORD, const RECT *);
static BOOL win32u_layered_hooked;

static void free_ck_dib(struct se_ck_wnd *s)
{
    if (!s) return;
    if (s->dib_dc)
    {
        if (s->dib_old) SelectObject(s->dib_dc, s->dib_old);
        if (s->dib_bm) DeleteObject(s->dib_bm);
        DeleteDC(s->dib_dc);
    }
    s->dib_dc = NULL;
    s->dib_bm = NULL;
    s->dib_old = NULL;
    s->dib_bits = NULL;
    s->dib_w = 0;
    s->dib_h = 0;
}

static BOOL ensure_ck_dib(struct se_ck_wnd *s, int w, int h)
{
    BITMAPINFO bmi;
    if (s->dib_dc && s->dib_bits && s->dib_w == w && s->dib_h == h) return TRUE;
    free_ck_dib(s);
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    s->dib_dc = CreateCompatibleDC(NULL);
    if (!s->dib_dc) return FALSE;
    s->dib_bm = CreateDIBSection(s->dib_dc, &bmi, DIB_RGB_COLORS, &s->dib_bits, NULL, 0);
    if (!s->dib_bm || !s->dib_bits)
    {
        free_ck_dib(s);
        return FALSE;
    }
    s->dib_old = SelectObject(s->dib_dc, s->dib_bm);
    s->dib_w = w;
    s->dib_h = h;
    return TRUE;
}

static BOOL is_shadow_hwnd(HWND hwnd)
{
    wchar_t cls[32] = { 0 };
    if (!hide_shadows || !hwnd || !IsWindow(hwnd)) return FALSE;
    if (!GetClassNameW(hwnd, cls, 31)) return FALSE;
    return _wcsnicmp(cls, L"XTPShadow", 9) == 0 || _wcsicmp(cls, L"SysShadow") == 0;
}

static void suppress_shadow_hwnd(HWND hwnd)
{
    HRGN empty;
    if (!hwnd || !IsWindow(hwnd)) return;
    empty = CreateRectRgn(0, 0, 0, 0);
    if (empty && !SetWindowRgn(hwnd, empty, FALSE)) DeleteObject(empty);
    ShowWindow(hwnd, SW_HIDE);
    if (debug_layered)
    {
        wchar_t cls[32] = { 0 };
        GetClassNameW(hwnd, cls, 31);
        fprintf(stderr, "memdc_gl layered: suppressed shadow %p (%ls)\n", hwnd, cls);
        fflush(stderr);
    }
}

static struct se_ck_wnd *find_ck_wnd_locked(HWND hwnd)
{
    int i;
    for (i = 0; i < MAX_CK_WNDS; i++)
        if (se_ck_wnds[i].hwnd == hwnd) return &se_ck_wnds[i];
    return NULL;
}

static void wmgl_fix_colorkey_radial(HWND hwnd)
{
    static HWND last_hwnd;
    static int last_w, last_h;
    LONG_PTR style, exstyle;
    COLORREF crKey = 0;
    BYTE alpha = 0;
    DWORD flags = 0;
    RECT rc;
    int w, h, inset;
    HRGN outer, inner;
    BOOL skip = FALSE;

    if (!colorkey_fix) return;
    if (is_shadow_hwnd(hwnd)) { suppress_shadow_hwnd(hwnd); return; }

    EnterCriticalSection(&lock);
    {
        struct se_ck_wnd *s = find_ck_wnd_locked(hwnd);
        if (s && s->has_pixel_rgn) skip = TRUE;
    }
    LeaveCriticalSection(&lock);
    if (skip) return;

    exstyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!(exstyle & WS_EX_LAYERED)) return;
    style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (!(style & WS_POPUP)) return;
    if (!GetLayeredWindowAttributes(hwnd, &crKey, &alpha, &flags)) return;
    if (!(flags & LWA_COLORKEY)) return;
    if (!GetWindowRect(hwnd, &rc)) return;
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (abs(w - h) > 4 || w < 120 || w > 2000) return;
    if (hwnd == last_hwnd && w == last_w && h == last_h) return;
    outer = CreateEllipticRgn(0, 0, w, h);
    if (!outer) return;
    inset = (w * 34) / 100;
    inner = CreateEllipticRgn(inset, inset, w - inset, h - inset);
    if (inner)
    {
        CombineRgn(outer, outer, inner, RGN_DIFF);
        DeleteObject(inner);
    }
    if (SetWindowRgn(hwnd, outer, TRUE))
    {
        last_hwnd = hwnd;
        last_w = w;
        last_h = h;
    }
    else
        DeleteObject(outer);
}

static DWORD scan_colorkey_spans(const uint32_t *bits, int w, int h, uint32_t key_rgb,
                                 RGNDATA **prd, DWORD *pcap, size_t *pnon_key, uint64_t *phash)
{
    RGNDATA *rd = *prd;
    RECT *rects = (RECT *)rd->Buffer;
    DWORD cap = *pcap, n_spans = 0;
    size_t non_key_px = 0;
    uint64_t hval = 14695981039346656037ULL;
    int y, x;

    hval ^= (uint64_t)(uint32_t)w | ((uint64_t)(uint32_t)h << 32);
    hval *= 1099511628211ULL;

    for (y = 0; y < h; y++)
    {
        const uint32_t *row = bits + (size_t)y * (size_t)w;
        x = 0;
        while (x < w)
        {
            int x0;
            while (x < w && (row[x] & 0x00FFFFFFu) == key_rgb) x++;
            if (x >= w) break;
            x0 = x;
            while (x < w && (row[x] & 0x00FFFFFFu) != key_rgb) x++;
            non_key_px += (size_t)(x - x0);
            if (n_spans == cap)
            {
                DWORD ncap = cap * 2;
                RGNDATA *nrd = realloc(rd, sizeof(RGNDATAHEADER) + (size_t)ncap * sizeof(RECT));
                if (!nrd) { *prd = rd; *pcap = cap; *pnon_key = 0; return 0; }
                rd = nrd;
                rects = (RECT *)rd->Buffer;
                cap = ncap;
            }
            rects[n_spans].left = x0;
            rects[n_spans].top = y;
            rects[n_spans].right = x;
            rects[n_spans].bottom = y + 1;
            hval ^= ((uint64_t)(uint32_t)x0) ^ ((uint64_t)(uint32_t)x << 16) ^ ((uint64_t)(uint32_t)y << 32);
            hval *= 1099511628211ULL;
            n_spans++;
        }
    }
    *prd = rd;
    *pcap = cap;
    *pnon_key = non_key_px;
    *phash = hval;
    return n_spans;
}

static void apply_colorkey_pixel_rgn(struct se_ck_wnd *s)
{
    RECT rc;
    int w, h;
    uint32_t key_rgb, *px;
    size_t total_px, k, non_key_px = 0;
    DWORD cap = 512, n_spans = 0;
    uint64_t rgn_hash = 0;
    RGNDATA *rd;
    HRGN rgn;

    if (!colorkey_fix || !s || !s->hwnd || !IsWindow(s->hwnd)) return;
    if (s->in_print) return;
    if (!GetWindowRect(s->hwnd, &rc)) return;
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w < 16 || h < 16 || w > 2400 || h > 2400) return;

    if (!ensure_ck_dib(s, w, h)) return;

    key_rgb = ((s->crKey & 0xFFu) << 16) | (s->crKey & 0xFF00u) | ((s->crKey >> 16) & 0xFFu);
    total_px = (size_t)w * (size_t)h;
    px = (uint32_t *)s->dib_bits;
    for (k = 0; k < total_px; k++) px[k] = key_rgb;

    /* Render offscreen via WM_PRINT so we never need to clear SetWindowRgn(NULL) before WM_PAINT. */
    s->in_print = TRUE;
    SendMessageW(s->hwnd, WM_PRINT, (WPARAM)s->dib_dc,
                 PRF_ERASEBKGND | PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN);
    s->in_print = FALSE;

    rd = malloc(sizeof(RGNDATAHEADER) + (size_t)cap * sizeof(RECT));
    if (!rd) return;

    n_spans = scan_colorkey_spans((const uint32_t *)s->dib_bits, w, h, key_rgb, &rd, &cap, &non_key_px, &rgn_hash);
    if (n_spans == 0 || non_key_px == 0)
    {
        /* Fallback for controls that ignore WM_PRINT: sample window DC directly. */
        HDC wdc = GetDCEx(s->hwnd, NULL, DCX_WINDOW | DCX_CACHE);
        if (!wdc) wdc = GetWindowDC(s->hwnd);
        if (wdc)
        {
            BitBlt(s->dib_dc, 0, 0, w, h, wdc, 0, 0, SRCCOPY);
            ReleaseDC(s->hwnd, wdc);
            n_spans = scan_colorkey_spans((const uint32_t *)s->dib_bits, w, h, key_rgb, &rd, &cap, &non_key_px, &rgn_hash);
        }
    }

    if (n_spans > 0 && non_key_px < total_px)
    {
        if (!s->has_pixel_rgn || rgn_hash != s->last_rgn_hash)
        {
            rd->rdh.dwSize = sizeof(RGNDATAHEADER);
            rd->rdh.iType = RDH_RECTANGLES;
            rd->rdh.nCount = n_spans;
            rd->rdh.nRgnSize = n_spans * sizeof(RECT);
            rd->rdh.rcBound.left = 0;
            rd->rdh.rcBound.top = 0;
            rd->rdh.rcBound.right = w;
            rd->rdh.rcBound.bottom = h;
            rgn = ExtCreateRegion(NULL, sizeof(RGNDATAHEADER) + n_spans * sizeof(RECT), rd);
            if (rgn)
            {
                if (SetWindowRgn(s->hwnd, rgn, TRUE))
                {
                    s->has_rgn = TRUE;
                    s->has_pixel_rgn = TRUE;
                    s->last_rgn_hash = rgn_hash;
                }
                else
                    DeleteObject(rgn);
            }
        }
    }
    s->last_scan_tick = GetTickCount64();
    free(rd);
}

static LRESULT CALLBACK colorkey_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct se_ck_wnd *s;
    WNDPROC orig = NULL;
    BOOL in_paint = FALSE, in_print = FALSE;

    if (process_exiting()) return DefWindowProcW(hwnd, msg, wp, lp);

    EnterCriticalSection(&lock);
    s = find_ck_wnd_locked(hwnd);
    if (s)
    {
        orig = s->orig_proc;
        in_paint = s->in_paint;
        in_print = s->in_print;
    }
    LeaveCriticalSection(&lock);

    if (!s || !orig) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
        EnterCriticalSection(&lock);
        if (s->hwnd == hwnd)
        {
            free_ck_dib(s);
            memset(s, 0, sizeof(*s));
        }
        LeaveCriticalSection(&lock);
        return CallWindowProcW(orig, hwnd, msg, wp, lp);
    }

    if (in_print)
        return CallWindowProcW(orig, hwnd, msg, wp, lp);

    if (msg == WM_PAINT && !in_paint)
    {
        LRESULT ret;
        EnterCriticalSection(&lock);
        if (s->hwnd == hwnd) s->in_paint = TRUE;
        LeaveCriticalSection(&lock);

        ret = CallWindowProcW(orig, hwnd, msg, wp, lp);

        {
            RECT rc = { 0 };
            ULONGLONG now = GetTickCount64();
            BOOL skip_scan = FALSE;
            if (s->has_pixel_rgn && GetWindowRect(hwnd, &rc))
            {
                int w = rc.right - rc.left, h = rc.bottom - rc.top;
                if (w == s->dib_w && h == s->dib_h && (now - s->last_scan_tick) < 150)
                    skip_scan = TRUE;
            }
            if (!skip_scan)
                apply_colorkey_pixel_rgn(s);
        }
        if (!s->has_rgn)
            wmgl_fix_colorkey_radial(hwnd);

        EnterCriticalSection(&lock);
        if (s->hwnd == hwnd) s->in_paint = FALSE;
        LeaveCriticalSection(&lock);
        return ret;
    }

    if ((msg == WM_SHOWWINDOW && wp) || msg == WM_SIZE)
    {
        LRESULT ret = CallWindowProcW(orig, hwnd, msg, wp, lp);
        if (IsWindowVisible(hwnd)) apply_colorkey_pixel_rgn(s);
        return ret;
    }

    return CallWindowProcW(orig, hwnd, msg, wp, lp);
}

static BOOL WINAPI se_SetLayeredWindowAttributes(HWND hwnd, COLORREF crKey, BYTE bAlpha, DWORD dwFlags)
{
    struct se_ck_wnd *slot = NULL;
    BOOL do_pixel_rgn = FALSE;
    BOOL ok;

    if (debug_layered)
    {
        wchar_t cls[32] = { 0 };
        RECT rc = { 0 };
        GetClassNameW(hwnd, cls, 31);
        GetWindowRect(hwnd, &rc);
        fprintf(stderr, "memdc_gl layered: SetLayeredWindowAttributes(%p '%ls' %ldx%ld key=%#08lx alpha=%u flags=%#lx)\n",
                hwnd, cls, (long)(rc.right - rc.left), (long)(rc.bottom - rc.top),
                (unsigned long)crKey, (unsigned)bAlpha, (unsigned long)dwFlags);
        fflush(stderr);
    }
    if (perf || perf_ui) InterlockedIncrement(&perf_layered_calls);
    if (is_shadow_hwnd(hwnd))
    {
        suppress_shadow_hwnd(hwnd);
        return TRUE;
    }

    if (colorkey_fix)
    {
        BOOL need_subclass = FALSE;
        EnterCriticalSection(&lock);
        slot = find_ck_wnd_locked(hwnd);
        if (dwFlags & LWA_COLORKEY)
        {
            if (!slot)
            {
                int i;
                for (i = 0; i < MAX_CK_WNDS; i++)
                {
                    if (!se_ck_wnds[i].hwnd || !IsWindow(se_ck_wnds[i].hwnd))
                    {
                        free_ck_dib(&se_ck_wnds[i]);
                        memset(&se_ck_wnds[i], 0, sizeof(se_ck_wnds[i]));
                        slot = &se_ck_wnds[i];
                        slot->hwnd = hwnd;
                        break;
                    }
                }
            }
            if (slot)
            {
                slot->crKey = crKey;
                if (!slot->orig_proc && GetWindowThreadProcessId(hwnd, NULL) == GetCurrentThreadId())
                    need_subclass = TRUE;
            }
        }
        else if (slot)
        {
            dwFlags |= LWA_COLORKEY;
            crKey = slot->crKey;
        }
        if (slot && !slot->in_paint && !slot->in_print && !slot->has_pixel_rgn)
            do_pixel_rgn = TRUE;
        LeaveCriticalSection(&lock);
        if (need_subclass)
        {
            WNDPROC cur = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
            if (cur && cur != colorkey_wndproc)
            {
                WNDPROC prev = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)colorkey_wndproc);
                if (prev)
                {
                    EnterCriticalSection(&lock);
                    slot = find_ck_wnd_locked(hwnd);
                    if (slot && !slot->orig_proc) slot->orig_proc = prev;
                    LeaveCriticalSection(&lock);
                }
            }
        }
    }

    if (wmgl_backstage && !wmgl_win_hook && hwnd)
        ensure_wmgl_win_hook(hwnd);

    /* Bypass redundant 100% opaque LWA_ALPHA layered surfaces and snap popup fade-ins to 100% opaque immediately. */
    if (!slot && dwFlags == LWA_ALPHA &&
        ((opaque_layered_fast && bAlpha == 255) ||
         (instant_popup && bAlpha >= 1 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_POPUP))))
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId())
        {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (ex & WS_EX_LAYERED)
            {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~(LONG_PTR)WS_EX_LAYERED);
                if (perf || perf_ui) InterlockedIncrement(&perf_exstyle_flips);
                if (IsWindowVisible(hwnd))
                    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
            }
            if (perf || perf_ui) InterlockedIncrement(&perf_layered_snapped);
            return TRUE;
        }
    }
    if (opaque_layered_fast)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId())
        {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (!(ex & WS_EX_LAYERED))
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
    }

    ok = (r_NtUserSetLayeredWindowAttributes ? r_NtUserSetLayeredWindowAttributes :
          (r_SetLayeredWindowAttributes ? r_SetLayeredWindowAttributes : SetLayeredWindowAttributes))(
        hwnd, crKey, bAlpha, dwFlags);

    if (slot && do_pixel_rgn && IsWindowVisible(hwnd))
        apply_colorkey_pixel_rgn(slot);
    return ok;
}

static BOOL WINAPI se_NtUserUpdateLayeredWindow(HWND hwnd, HDC hdcDst, const POINT *pptDst, const SIZE *psize,
                                                HDC hdcSrc, const POINT *pptSrc, COLORREF crKey,
                                                const BLENDFUNCTION *pblend, DWORD dwFlags, const RECT *dirty)
{
    if (debug_layered)
    {
        wchar_t cls[32] = { 0 };
        GetClassNameW(hwnd, cls, 31);
        fprintf(stderr, "memdc_gl layered: UpdateLayeredWindow(%p '%ls' %ldx%ld key=%#08lx flags=%#lx alpha=%u af=%u)\n",
                hwnd, cls, psize ? (long)psize->cx : -1L, psize ? (long)psize->cy : -1L,
                (unsigned long)crKey, (unsigned long)dwFlags,
                pblend ? (unsigned)pblend->SourceConstantAlpha : 255u,
                pblend ? (unsigned)pblend->AlphaFormat : 0u);
        fflush(stderr);
    }
    if (wmgl_backstage && !wmgl_win_hook && hwnd)
        ensure_wmgl_win_hook(hwnd);
    if (perf || perf_ui) InterlockedIncrement(&perf_layered_calls);
    if (is_shadow_hwnd(hwnd))
    {
        suppress_shadow_hwnd(hwnd);
        return TRUE;
    }
    /* Convert ULW_COLORKEY to per-pixel ULW_ALPHA so macOS winemac.drv renders transparent background instead of black. */
    if (colorkey_fix && (dwFlags & ULW_COLORKEY) && hdcSrc && psize &&
        psize->cx > 0 && psize->cy > 0 && psize->cx <= 2400 && psize->cy <= 2400)
    {
        int w = psize->cx, h = psize->cy;
        BOOL ok = FALSE;
        BOOL ready = FALSE;

        EnterCriticalSection(&ulw_lock);
        if (!ulw_dc || !ulw_bm || !ulw_bits || ulw_w < w || ulw_h < h)
        {
            int nw = (w > ulw_w) ? w : ulw_w;
            int nh = (h > ulw_h) ? h : ulw_h;
            BITMAPINFO bmi;
            if (ulw_dc)
            {
                if (ulw_old) SelectObject(ulw_dc, ulw_old);
                if (ulw_bm) DeleteObject(ulw_bm);
                DeleteDC(ulw_dc);
                ulw_dc = NULL; ulw_bm = NULL; ulw_old = NULL; ulw_bits = NULL;
                ulw_w = 0; ulw_h = 0;
            }
            ulw_dc = CreateCompatibleDC(NULL);
            if (ulw_dc)
            {
                memset(&bmi, 0, sizeof(bmi));
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = nw;
                bmi.bmiHeader.biHeight = -nh;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                ulw_bm = CreateDIBSection(ulw_dc, &bmi, DIB_RGB_COLORS, &ulw_bits, NULL, 0);
                if (ulw_bm && ulw_bits)
                {
                    ulw_old = (HBITMAP)SelectObject(ulw_dc, ulw_bm);
                    ulw_w = nw;
                    ulw_h = nh;
                    ready = TRUE;
                }
                else
                {
                    if (ulw_bm) DeleteObject(ulw_bm);
                    DeleteDC(ulw_dc);
                    ulw_dc = NULL; ulw_bm = NULL; ulw_old = NULL; ulw_bits = NULL;
                }
            }
        }
        else
        {
            ready = TRUE;
        }
        if (ready)
        {
            uint32_t key_rgb = ((crKey & 0xFFu) << 16) | (crKey & 0xFF00u) | ((crKey >> 16) & 0xFFu);
            BYTE ca = ((dwFlags & ULW_ALPHA) && pblend) ? pblend->SourceConstantAlpha : 255;
            int y, x;
            POINT zero_pt = { 0, 0 };
            BLENDFUNCTION bf;
            DWORD new_flags = (dwFlags & ~ULW_COLORKEY) | ULW_ALPHA;

            BitBlt(ulw_dc, 0, 0, w, h, hdcSrc,
                   pptSrc ? pptSrc->x : 0, pptSrc ? pptSrc->y : 0, SRCCOPY);
            for (y = 0; y < h; y++)
            {
                uint32_t *px = (uint32_t *)ulw_bits + (size_t)y * (size_t)ulw_w;
                for (x = 0; x < w; x++)
                {
                    uint32_t rgb = px[x] & 0x00FFFFFFu;
                    if (rgb == key_rgb)
                    {
                        px[x] = 0;
                    }
                    else if (ca == 255)
                    {
                        px[x] = rgb | 0xFF000000u;
                    }
                    else
                    {
                        uint32_t b = ((rgb & 0xFFu) * ca + 127u) / 255u;
                        uint32_t g = (((rgb >> 8) & 0xFFu) * ca + 127u) / 255u;
                        uint32_t r = (((rgb >> 16) & 0xFFu) * ca + 127u) / 255u;
                        px[x] = ((uint32_t)ca << 24) | (r << 16) | (g << 8) | b;
                    }
                }
            }
            bf.BlendOp = AC_SRC_OVER;
            bf.BlendFlags = 0;
            bf.SourceConstantAlpha = 255;
            bf.AlphaFormat = AC_SRC_ALPHA;
            ok = r_NtUserUpdateLayeredWindow(hwnd, hdcDst, pptDst, psize, ulw_dc, &zero_pt,
                                             0, &bf, new_flags, dirty);
            LeaveCriticalSection(&ulw_lock);
            return ok;
        }
        LeaveCriticalSection(&ulw_lock);
    }
    return r_NtUserUpdateLayeredWindow(hwnd, hdcDst, pptDst, psize, hdcSrc, pptSrc, crKey, pblend, dwFlags, dirty);
}

static BOOL WINAPI se_UpdateLayeredWindow(HWND hwnd, HDC hdcDst, POINT *pptDst, SIZE *psize,
                                          HDC hdcSrc, POINT *pptSrc, COLORREF crKey,
                                          BLENDFUNCTION *pblend, DWORD dwFlags)
{
    if (r_NtUserUpdateLayeredWindow)
        return se_NtUserUpdateLayeredWindow(hwnd, hdcDst, pptDst, psize, hdcSrc, pptSrc, crKey, pblend, dwFlags, NULL);
    if (debug_layered)
    {
        wchar_t cls[32] = { 0 };
        GetClassNameW(hwnd, cls, 31);
        fprintf(stderr, "memdc_gl layered: UpdateLayeredWindow(%p '%ls' %ldx%ld key=%#08lx flags=%#lx)\n",
                hwnd, cls, psize ? (long)psize->cx : -1L, psize ? (long)psize->cy : -1L,
                (unsigned long)crKey, (unsigned long)dwFlags);
        fflush(stderr);
    }
    if (perf || perf_ui) InterlockedIncrement(&perf_layered_calls);
    if (is_shadow_hwnd(hwnd))
    {
        suppress_shadow_hwnd(hwnd);
        return TRUE;
    }
    return (r_UpdateLayeredWindow ? r_UpdateLayeredWindow : UpdateLayeredWindow)(
        hwnd, hdcDst, pptDst, psize, hdcSrc, pptSrc, crKey, pblend, dwFlags);
}

static void wmgl_on_winevent(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                             LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime)
{
    DWORD cur_tid;
    HWND hiding, par, gpar;
    LONG_PTR style;
    BOOL is_child, defer_sync, is_relevant_child = FALSE;
    int i;
    (void)hook; (void)dwEventThread; (void)dwmsEventTime;

    if (process_exiting()) return;
    if (in_cover_update)
    {
        InterlockedExchange(&wmgl_covers_dirty, 1);
        wmgl_arm_settle_timer();
        return;
    }
    if (idObject != OBJID_WINDOW || idChild != 0 || !hwnd) return;
    if (event != EVENT_OBJECT_CREATE && event != EVENT_OBJECT_DESTROY &&
        event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_HIDE &&
        event != EVENT_OBJECT_REORDER && event != EVENT_OBJECT_FOCUS &&
        event != EVENT_OBJECT_LOCATIONCHANGE)
        return;
    if (is_wmgl_cover_hwnd(hwnd)) return;
    if (is_wmgl) ui_hole_try();
    if (ui_trace.on)
    {
        ui_trace_window(event, hwnd);
        if (is_tracked_gl_hwnd(GetAncestor(hwnd, GA_PARENT))) ui_trace_box(event, hwnd);
    }
    if (perf || perf_ui) InterlockedIncrement(&perf_wev_total);

    if (event == EVENT_OBJECT_FOCUS)
    {
        cur_tid = GetCurrentThreadId();
        for (i = 0; i < MAX_WMGL_VIEWS; i++)
        {
            if (wmgl_views[i].gl_hwnd && wmgl_views[i].tid == cur_tid)
            {
                wmgl_arm_settle_timer();
                break;
            }
        }
        return;
    }

    style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    is_child = (style & WS_CHILD) != 0;

    /* Top-level / WS_POPUP windows (DECEditDlg, QuickBar, tooltips, menus, Radial Menu) never
     * participate in GW_HWNDPREV child-sibling occlusion inside se_main_root. */
    if (!is_child)
    {
        if (event == EVENT_OBJECT_SHOW)
            wmgl_fix_colorkey_radial(hwnd);
        if (wmgl_backstage && (!se_main_root || hwnd == se_main_root) &&
            (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_REORDER))
        {
            wmgl_sync_remote_children(hwnd, FALSE);
        }
        else if (perf || perf_ui)
            InterlockedIncrement(&perf_wev_skip);
        return;
    }

    par = GetParent(hwnd);
    gpar = par ? GetParent(par) : NULL;
    if (!se_main_root || par == se_main_root || gpar == se_main_root)
        is_relevant_child = TRUE;
    else
    {
        for (i = 0; i < MAX_WMGL_VIEWS; i++)
        {
            HWND gv = wmgl_views[i].gl_hwnd;
            if (!gv) continue;
            if (gv == hwnd || IsChild(hwnd, gv) || (par && IsChild(par, gv)))
            {
                is_relevant_child = TRUE;
                break;
            }
        }
    }

    if (!is_relevant_child)
    {
        if (wmgl_backstage && event == EVENT_OBJECT_CREATE)
        {
            enum_remote_child_cb(hwnd, (LPARAM)GetCurrentProcessId());
            wmgl_schedule_remote_settle();
        }
        else if (perf || perf_ui)
            InterlockedIncrement(&perf_wev_skip);
        return;
    }

    cur_tid = GetCurrentThreadId();
    hiding = (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) ? hwnd : NULL;
    defer_sync = (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_REORDER);

    if (event != EVENT_OBJECT_CREATE)
    {
        LARGE_INTEGER ct0, ct1;
        BOOL track_perf = (perf || perf_ui);
        BOOL any_tid_view = FALSE;
        BOOL is_view_or_anc = FALSE;
        RECT ev_rc = { 0 };
        BOOL have_ev_rc = FALSE;
        if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_REORDER)
        {
            for (i = 0; i < MAX_WMGL_VIEWS; i++)
            {
                HWND gv = wmgl_views[i].gl_hwnd;
                if (gv && (gv == hwnd || IsChild(hwnd, gv))) { is_view_or_anc = TRUE; break; }
            }
            if (!(style & WS_VISIBLE) && !is_view_or_anc)
            {
                if (track_perf) InterlockedIncrement(&perf_wev_skip);
                goto after_covers;
            }
            if (event == EVENT_OBJECT_LOCATIONCHANGE && !is_view_or_anc)
                have_ev_rc = GetWindowRect(hwnd, &ev_rc);
        }
        if (track_perf) QueryPerformanceCounter(&ct0);
        for (i = 0; i < MAX_WMGL_VIEWS; i++)
        {
            if (!wmgl_views[i].gl_hwnd) continue;
            if (event == EVENT_OBJECT_DESTROY &&
                (wmgl_views[i].gl_hwnd == hwnd || IsChild(hwnd, wmgl_views[i].gl_hwnd)))
            {
                if (wmgl_views[i].sync_rc && r_DeleteContext) r_DeleteContext(wmgl_views[i].sync_rc);
                memset(&wmgl_views[i], 0, sizeof(wmgl_views[i]));
                wmgl_views[i].last_vis = -1;
                wmgl_need_forget_sweep = TRUE;
                wmgl_arm_settle_timer();
                continue;
            }
            if (wmgl_views[i].tid == cur_tid)
            {
                if (have_ev_rc && wmgl_views[i].last_count == 0 && wmgl_views[i].last_vis > 0 &&
                    wmgl_views[i].has_last_rect)
                {
                    const RECT *gr = &wmgl_views[i].last_gl_scr;
                    if (ev_rc.right <= gr->left || ev_rc.left >= gr->right ||
                        ev_rc.bottom <= gr->top || ev_rc.top >= gr->bottom)
                        continue;
                }
                any_tid_view = TRUE;
                wmgl_update_view_covers(&wmgl_views[i], hiding, defer_sync);
            }
        }
        if (any_tid_view && (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_SHOW ||
                             event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_REORDER))
        {
            wmgl_arm_settle_timer();
        }
        if (track_perf)
        {
            QueryPerformanceCounter(&ct1);
            InterlockedIncrement(&perf_cover_runs);
            InterlockedExchangeAdd64(&perf_cover_qpc, ct1.QuadPart - ct0.QuadPart);
        }
    }
after_covers:
    if (wmgl_backstage)
    {
        if (event == EVENT_OBJECT_CREATE)
        {
            enum_remote_child_cb(hwnd, (LPARAM)GetCurrentProcessId());
            wmgl_schedule_remote_settle();
        }
        else if (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_HIDE ||
                 event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_REORDER)
        {
            if (!se_main_root || par == se_main_root)
                wmgl_sync_remote_children(hwnd, FALSE);
            else
                wmgl_schedule_remote_settle();
        }
        if (event == EVENT_OBJECT_HIDE)
            wmgl_arm_settle_timer();
    }
}

static void CALLBACK wmgl_cover_winevent(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                         LONG idObject, LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime)
{
    BOOL timed = ui_trace.on && ui_call_begin();
    wmgl_on_winevent(hook, event, hwnd, idObject, idChild, dwEventThread, dwmsEventTime);
    if (timed) ui_call_end(UI_CALL_EVENTS, NULL, event);
}

static void wmgl_register_view(HWND gl_hwnd, HDC hdc, HGLRC rc)
{
    wchar_t cls[32] = { 0 };
    DWORD tid;
    BOOL is_new = FALSE;
    int i, free_slot = -1;

    if (!gl_hwnd || !wmgl_backstage || process_exiting()) return;

    /* Fast-path: gl_hwnd is already tracked; update handles without Win32/EnumChildWindows roundtrips,
     * unless this view still holds stale covers (e.g. after a Z-order-only MDI tab activation). */
    EnterCriticalSection(&lock);
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd == gl_hwnd)
        {
            DWORD cur_tid = GetCurrentThreadId();
            BOOL had_covers = (wmgl_views[i].last_count > 0 && wmgl_views[i].tid == cur_tid);
            int slot = i;
            wmgl_views[i].hdc = hdc;
            wmgl_views[i].rc = rc;
            if (!had_covers) wmgl_views[i].needs_placement_sync = FALSE;
            LeaveCriticalSection(&lock);
            if (had_covers) wmgl_reconcile_active_view(slot, cur_tid);
            return;
        }
    }
    LeaveCriticalSection(&lock);

    if (!(GetWindowLongPtrW(gl_hwnd, GWL_STYLE) & WS_CHILD)) return;
    GetClassNameW(gl_hwnd, cls, 31);
    if (!wcscmp(cls, L"MemDcGLHelper") || !wcscmp(cls, L"MemDcGLCover")) return;

    tid = GetWindowThreadProcessId(gl_hwnd, NULL);
    if (!tid) return;

    ensure_wmgl_win_hook(gl_hwnd);
    EnterCriticalSection(&lock);
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd == gl_hwnd)
        {
            wmgl_views[i].tid = tid;
            wmgl_views[i].hdc = hdc;
            wmgl_views[i].rc = rc;
            wmgl_views[i].needs_placement_sync = FALSE;
            free_slot = i;
            break;
        }
        if (free_slot < 0 && (!wmgl_views[i].gl_hwnd || !IsWindow(wmgl_views[i].gl_hwnd)))
            free_slot = i;
    }
    if (free_slot >= 0 && wmgl_views[free_slot].gl_hwnd != gl_hwnd)
    {
        if (wmgl_views[free_slot].sync_rc && r_DeleteContext) r_DeleteContext(wmgl_views[free_slot].sync_rc);
        memset(&wmgl_views[free_slot], 0, sizeof(wmgl_views[free_slot]));
        wmgl_views[free_slot].gl_hwnd = gl_hwnd;
        wmgl_views[free_slot].tid = tid;
        wmgl_views[free_slot].hdc = hdc;
        wmgl_views[free_slot].rc = rc;
        wmgl_views[free_slot].last_vis = IsWindowVisible(gl_hwnd) ? 1 : 0;
        is_new = TRUE;
        TRACE("wmgl tracking gl_hwnd=%p tid=%lu slot=%d\n", gl_hwnd, (unsigned long)tid, free_slot);
    }
    LeaveCriticalSection(&lock);

    if (is_new && free_slot >= 0 && tid == GetCurrentThreadId())
    {
        wmgl_update_view_covers(&wmgl_views[free_slot], NULL, FALSE);
        wmgl_sync_remote_children(gl_hwnd, TRUE);
        wmgl_schedule_remote_settle();
        if (wmgl_remote_poll && !wmgl_remote_poll_timer_id)
            wmgl_remote_poll_timer_id = SetTimer(NULL, 0, 250, wmgl_remote_poll_timer);
    }
}
static DWORD tls_glstate = TLS_OUT_OF_INDEXES;
static int  (WINAPI *orig_StretchDIBits)(HDC, int, int, int, int, int, int, int, int, const VOID *, const BITMAPINFO *, UINT, DWORD);

struct gl_scale_state
{
    GLint app_vp[4];
    BOOL has_vp;
    GLint app_sc[4];
    BOOL has_sc;
    GLuint draw_fbo, read_fbo, cur_rb, cur_tex2d, cur_tex_rect;
    GLuint dirty_draw_fbo;
    GLenum read_buf;
    GLuint back_lineage_fbo;
    uint64_t back_lineage_gen;
    GLint back_lineage_w, back_lineage_h;
    uint64_t default_fb_gen;
    uint64_t depth_gen;
    HDC last_dc;
    HGLRC last_rc;
    struct rc_state *rcs;   /* state of the context current on this thread */
    GLenum list_mode;       /* glNewList mode while a display list is being compiled, else 0 */
};

/* OpenGL keeps the draw buffer, framebuffer bindings and attribute stack per context, and pending front-buffer
 * drawing belongs to one window. current_draw_buffer and front_dirty describe the current context only;
 * switch_context_begin/_end save and restore them here. */
#define RC_ATTRIB_DEPTH 32
#define RC_MAX_RECT_TEX 16
struct rc_rect_tex_entry
{
    GLuint tex;
    GLenum ifmt;
    GLsizei w, h;
};
struct rc_state
{
    HGLRC rc;
    HDC dc;
    GLenum draw_buffer;
    GLenum read_buffer;
    BOOL dbl_known, doublebuffer;
    BOOL state_valid;
    GLboolean scissor_en, discard_en, srgb_en, color_mask[4], depth_mask;
    BOOL depth_mask_known;
    GLuint stencil_mask_front, stencil_mask_back;
    BOOL front_dirty;
    GLuint draw_fbo, read_fbo;
    GLuint array_buffer;         /* GL_ARRAY_BUFFER_BINDING, see tracked_array_buffer */
    BOOL array_buffer_known;
    int attrib_depth;
    struct { GLbitfield mask; GLenum draw_buffer; GLenum read_buffer; GLuint fbo; } attribs[RC_ATTRIB_DEPTH];
    GLuint seed_tex, seed_fbo;   /* seed_memdc upload objects */
    int seed_w, seed_h;
    GLuint read_pbo;             /* copy_back pixel buffer */
    size_t read_pbo_size;
    /* GPU-only stencil -> GL_TEXTURE_RECTANGLE transfer for Visual.dll!JRenderHiliteA */
    GLuint hilite_stencil_fbo, hilite_stencil_tex, hilite_dst_fbo, hilite_dst_tex, hilite_vao, hilite_prog;
    GLenum hilite_stencil_fmt, hilite_stencil_attach;
    GLsizei hilite_w, hilite_h;
    BOOL hilite_init_done, hilite_gpu_failed;
    BOOL pending_stencil_valid;
    const void *pending_stencil_ptr;
    GLsizei pending_stencil_w, pending_stencil_h;
    struct rc_rect_tex_entry rect_tex[RC_MAX_RECT_TEX];
    /* Reusable texture + quad shader for fast glDrawPixels (MEMDC_GL_FAST_DRAWPIX=1) */
    GLuint drawpix_tex, drawpix_prog, drawpix_vao;
    GLint drawpix_u_rect, drawpix_u_uv, drawpix_u_z;
    GLsizei drawpix_w, drawpix_h;
    BOOL drawpix_init_done, drawpix_failed;
    /* The window's depth and stencil from before the last present (window_depth_save) */
    struct region *kept_depth;
    BOOL kept_waiting, kept_checked, kept_failed;
    HWND kept_wnd;
    int kept_w, kept_h;
    struct rc_state *next;
};
static struct rc_state *rc_states;
static void switch_context_begin(HDC hdc, HGLRC rc);
static void switch_context_end(HDC hdc, HGLRC rc);
static void release_transfer_objects(HGLRC rc);
static void forget_rc_state(HGLRC rc);

/* ---- FBO Content-Generation CPU Readback Cache (MEMDC_GL_READPIX_CACHE=1) ---- */
#define RPIX_FBO_BUCKETS 512
#define RPIX_FBO_MASK (RPIX_FBO_BUCKETS - 1)
#define RPIX_CACHE_SLOTS 16
#define RPIX_SLOT_MAX_BYTES (64u * 1024u * 1024u)
#define RPIX_TOTAL_MAX_BYTES (128u * 1024u * 1024u)

struct rpix_fbo_entry
{
    HGLRC rc;
    GLuint fbo;
    uint64_t gen;
    GLuint color_tex;
    BYTE state;   /* 0 = empty, 1 = used, 2 = tombstone */
};

struct rpix_cache_slot
{
    HGLRC rc;
    HDC dc;
    GLuint eff_fbo;
    uint64_t eff_gen;
    GLenum read_buf;
    GLint x, y;
    GLsizei w, h;
    GLenum format;
    GLint align;
    BYTE *data;
    size_t data_bytes;
    size_t cap;
    uint64_t lru;
};

static CRITICAL_SECTION rpix_lock;
static volatile LONGLONG rpix_gen_seq = 1;
static struct rpix_fbo_entry rpix_fbos[RPIX_FBO_BUCKETS];
static volatile LONG rpix_fbo_active;
static int rpix_fbo_tombstones;
static struct rpix_cache_slot rpix_slots[RPIX_CACHE_SLOTS];
static size_t rpix_total_bytes;
static int rpix_used_slots;
static uint64_t rpix_lru_clock;

static uint64_t rpix_next_gen(void)
{
    return (uint64_t)InterlockedIncrement64(&rpix_gen_seq);
}

static unsigned rpix_fbo_hash(HGLRC rc, GLuint fbo)
{
    uint64_t x = ((uint64_t)(uintptr_t)rc * 0x9e3779b97f4a7c15ULL) ^ ((uint64_t)fbo * 0xbf58476d1ce4e5b9ULL);
    x ^= x >> 32;
    return (unsigned)x & RPIX_FBO_MASK;
}

static void rpix_fbo_rehash_locked(void)
{
    struct rpix_fbo_entry tmp[RPIX_FBO_BUCKETS];
    int i;
    memset(tmp, 0, sizeof(tmp));
    rpix_fbo_active = 0;
    rpix_fbo_tombstones = 0;
    for (i = 0; i < RPIX_FBO_BUCKETS; i++)
    {
        if (rpix_fbos[i].state == 1)
        {
            unsigned idx = rpix_fbo_hash(rpix_fbos[i].rc, rpix_fbos[i].fbo);
            while (tmp[idx].state == 1) idx = (idx + 1) & RPIX_FBO_MASK;
            tmp[idx] = rpix_fbos[i];
            rpix_fbo_active++;
        }
    }
    memcpy(rpix_fbos, tmp, sizeof(rpix_fbos));
}

static struct rpix_fbo_entry *rpix_fbo_find_locked(HGLRC rc, GLuint fbo, BOOL create)
{
    unsigned idx, step;
    int first_tomb = -1;
    if (!fbo) return NULL;
    if (create && rpix_fbo_active + rpix_fbo_tombstones > (RPIX_FBO_BUCKETS * 3) / 4)
        rpix_fbo_rehash_locked();
    idx = rpix_fbo_hash(rc, fbo);
    for (step = 0; step < RPIX_FBO_BUCKETS; step++)
    {
        struct rpix_fbo_entry *e = &rpix_fbos[idx];
        if (e->state == 0)
        {
            if (!create || rpix_fbo_active >= RPIX_FBO_BUCKETS - 16) return NULL;
            if (first_tomb >= 0)
            {
                e = &rpix_fbos[first_tomb];
                rpix_fbo_tombstones--;
            }
            e->rc = rc;
            e->fbo = fbo;
            e->gen = 0;
            e->color_tex = 0;
            e->state = 1;
            InterlockedIncrement(&rpix_fbo_active);
            return e;
        }
        if (e->state == 1 && e->rc == rc && e->fbo == fbo)
            return e;
        if (e->state == 2 && first_tomb < 0)
            first_tomb = (int)idx;
        idx = (idx + 1) & RPIX_FBO_MASK;
    }
    return NULL;
}

static void rpix_slot_free_locked(struct rpix_cache_slot *s)
{
    if (s->data)
    {
        free(s->data);
        s->data = NULL;
    }
    if (s->cap)
    {
        rpix_total_bytes -= s->cap;
        s->cap = 0;
    }
    if (s->eff_gen)
    {
        s->eff_gen = 0;
        if (rpix_used_slots > 0) rpix_used_slots--;
    }
    s->data_bytes = 0;
    s->lru = 0;
}

static uint64_t rpix_get_or_init_fbo_gen(HGLRC rc, GLuint fbo)
{
    struct rpix_fbo_entry *e;
    struct gl_scale_state *st;
    uint64_t g;
    if (!fbo) return 0;
    st = (tls_glstate != TLS_OUT_OF_INDEXES) ? TlsGetValue(tls_glstate) : NULL;
    if (st && st->dirty_draw_fbo == fbo) st->dirty_draw_fbo = 0;
    EnterCriticalSection(&rpix_lock);
    e = rpix_fbo_find_locked(rc, fbo, TRUE);
    if (e)
    {
        if (!e->gen) e->gen = rpix_next_gen();
        g = e->gen;
    }
    else
    {
        g = rpix_next_gen();
    }
    LeaveCriticalSection(&rpix_lock);
    return g;
}

static void rpix_invalidate_fbo(HGLRC rc, GLuint fbo)
{
    struct rpix_fbo_entry *e;
    if (!fbo) return;
    if (InterlockedCompareExchange(&rpix_fbo_active, 0, 0) == 0) return;
    EnterCriticalSection(&rpix_lock);
    e = rpix_fbo_find_locked(rc, fbo, FALSE);
    if (e) e->gen = rpix_next_gen();
    LeaveCriticalSection(&rpix_lock);
}

static void rpix_delete_fbo(HGLRC rc, GLuint fbo)
{
    struct rpix_fbo_entry *e;
    int i;
    if (!fbo) return;
    EnterCriticalSection(&rpix_lock);
    e = rpix_fbo_find_locked(rc, fbo, FALSE);
    if (e)
    {
        e->rc = NULL;
        e->fbo = 0;
        e->gen = 0;
        e->color_tex = 0;
        e->state = 2;
        InterlockedDecrement(&rpix_fbo_active);
        rpix_fbo_tombstones++;
    }
    for (i = 0; i < RPIX_CACHE_SLOTS; i++)
    {
        if (rpix_slots[i].rc == rc && rpix_slots[i].eff_fbo == fbo && rpix_slots[i].data)
            rpix_slot_free_locked(&rpix_slots[i]);
    }
    LeaveCriticalSection(&rpix_lock);
}

static void rpix_delete_context(HGLRC rc)
{
    int i;
    if (!rc) return;
    EnterCriticalSection(&rpix_lock);
    for (i = 0; i < RPIX_FBO_BUCKETS; i++)
    {
        if (rpix_fbos[i].state == 1 && rpix_fbos[i].rc == rc)
        {
            rpix_fbos[i].rc = NULL;
            rpix_fbos[i].fbo = 0;
            rpix_fbos[i].gen = 0;
            rpix_fbos[i].color_tex = 0;
            rpix_fbos[i].state = 2;
            InterlockedDecrement(&rpix_fbo_active);
            rpix_fbo_tombstones++;
        }
    }
    for (i = 0; i < RPIX_CACHE_SLOTS; i++)
    {
        if (rpix_slots[i].rc == rc && (rpix_slots[i].data || rpix_slots[i].eff_gen))
            rpix_slot_free_locked(&rpix_slots[i]);
    }
    LeaveCriticalSection(&rpix_lock);
}

static void rpix_record_fbo_tex(HGLRC rc, GLuint fbo, GLuint tex)
{
    struct rpix_fbo_entry *e;
    if (!fbo) return;
    EnterCriticalSection(&rpix_lock);
    e = rpix_fbo_find_locked(rc, fbo, TRUE);
    if (e)
    {
        e->color_tex = tex;
        e->gen = rpix_next_gen();
    }
    LeaveCriticalSection(&rpix_lock);
}

static void rpix_invalidate_tex(GLuint tex)
{
    int i;
    if (!tex) return;
    if (InterlockedCompareExchange(&rpix_fbo_active, 0, 0) == 0) return;
    EnterCriticalSection(&rpix_lock);
    for (i = 0; i < RPIX_FBO_BUCKETS; i++)
    {
        if (rpix_fbos[i].state == 1 && rpix_fbos[i].color_tex == tex)
            rpix_fbos[i].gen = rpix_next_gen();
    }
    LeaveCriticalSection(&rpix_lock);
}

static void rpix_invalidate_default_fb(void)
{
    struct gl_scale_state *st;
    if (!readpix_cache || tls_glstate == TLS_OUT_OF_INDEXES) return;
    st = TlsGetValue(tls_glstate);
    if (st)
    {
        st->default_fb_gen = rpix_next_gen();
        st->back_lineage_gen = 0;
    }
}

/* ---- Depth buffer readback cache for JRC::GetDepth (MEMDC_GL_DEPTH_CACHE=1) ---- */
#define DEPTH_CACHE_MAX_FLOATS (8u * 1024u * 1024u)
struct depth_cache_state
{
    HGLRC rc;
    HDC dc;
    GLuint rfb;
    uint64_t depth_gen;
    GLint vp_x, vp_y;
    GLsizei vp_w, vp_h;
    int miss_count;
    BOOL valid;
    float *data;
    size_t cap_floats;
};
static struct depth_cache_state dcache;

static void window_depth_put_back(struct gl_scale_state *st, const char *why);

/* Call before anything that draws into the window or reads its depth. */
static inline void window_depth_use(struct gl_scale_state *st, const char *why)
{
    if (st && st->rcs && st->rcs->kept_waiting && !st->list_mode) window_depth_put_back(st, why);
}

static void depth_mark_dirty(BOOL is_clear_or_blit, GLbitfield mask)
{
    struct gl_scale_state *st;
    if (tls_glstate == TLS_OUT_OF_INDEXES) return;
    st = TlsGetValue(tls_glstate);
    if (!is_clear_or_blit && st && !st->draw_fbo) window_depth_use(st, "a draw");
    if (!depth_cache) return;
    if (!st || st->list_mode == GL_COMPILE) return;
    if (is_clear_or_blit)
    {
        if (!mask || (mask & 0x00000100 /* GL_DEPTH_BUFFER_BIT */))
            st->depth_gen = rpix_next_gen();
        return;
    }
    if (st->rcs && st->rcs->depth_mask_known && st->rcs->depth_mask == GL_FALSE)
        return;
    st->depth_gen = rpix_next_gen();
}

static BOOL lists_set_depth_mask;   /* a display list contains glDepthMask */

/* A display list has drawn. If lists set the depth mask themselves, its tracked value says nothing. */
static void depth_mark_list_dirty(void)
{
    struct gl_scale_state *st;
    st = (tls_glstate != TLS_OUT_OF_INDEXES) ? TlsGetValue(tls_glstate) : NULL;
    if (st && !st->draw_fbo) window_depth_use(st, "a display list");
    if (!lists_set_depth_mask) { depth_mark_dirty(FALSE, 0); return; }
    depth_mark_dirty(TRUE, 0);
    st = (tls_glstate != TLS_OUT_OF_INDEXES) ? TlsGetValue(tls_glstate) : NULL;
    if (st && st->rcs && st->list_mode != GL_COMPILE) st->rcs->depth_mask_known = FALSE;
}

static void depth_cache_delete_context(HGLRC rc)
{
    if (!rc) return;
    EnterCriticalSection(&rpix_lock);
    if (dcache.rc == rc)
    {
        dcache.rc = NULL;
        dcache.dc = NULL;
        dcache.rfb = 0;
        dcache.depth_gen = 0;
        dcache.miss_count = 0;
        dcache.valid = FALSE;
    }
    LeaveCriticalSection(&rpix_lock);
}

static GLenum current_draw_buffer;

static BOOL front_dirty;
static void rpix_mark_draw_dirty(void)
{
    struct gl_scale_state *st = (tls_glstate != TLS_OUT_OF_INDEXES) ? TlsGetValue(tls_glstate) : NULL;
    if (st && st->draw_fbo)
    {
        if (readpix_cache && st->dirty_draw_fbo != st->draw_fbo)
        {
            HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
            rpix_invalidate_fbo(cur_rc, st->draw_fbo);
            st->dirty_draw_fbo = st->draw_fbo;
        }
        return;
    }
    if (st && st->list_mode == GL_COMPILE) return;   /* recorded, not drawn */
    /* Every draw into GL_FRONT needs a present at the next glFlush/glFinish, not only glBegin. */
    if (is_wmgl && !current_md() && (current_draw_buffer == 0x0404 || current_draw_buffer == 0x0408))
        front_dirty = TRUE;
    if (!readpix_cache || !st) return;
    if (current_draw_buffer != 0x0404 /* GL_FRONT */)
    {
        st->default_fb_gen = rpix_next_gen();
        st->back_lineage_gen = 0;
    }
}

static BOOL rpix_cache_lookup(HGLRC rc, HDC dc, GLuint eff_fbo, uint64_t eff_gen, GLenum rb,
                              GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLint align,
                              void *dst_pixels, size_t expected_bytes)
{
    int i;
    if (!eff_gen || !dst_pixels || expected_bytes == 0) return FALSE;
    EnterCriticalSection(&rpix_lock);
    for (i = 0; i < RPIX_CACHE_SLOTS; i++)
    {
        struct rpix_cache_slot *s = &rpix_slots[i];
        if (s->data && s->eff_gen == eff_gen && s->eff_fbo == eff_fbo &&
            s->rc == rc && s->dc == dc && s->read_buf == rb &&
            s->x == x && s->y == y && s->w == w && s->h == h &&
            s->format == fmt && s->align == align && s->data_bytes == expected_bytes)
        {
            s->lru = ++rpix_lru_clock;
            memcpy(dst_pixels, s->data, expected_bytes);
            LeaveCriticalSection(&rpix_lock);
            return TRUE;
        }
    }
    LeaveCriticalSection(&rpix_lock);
    return FALSE;
}

static void rpix_cache_store(HGLRC rc, HDC dc, GLuint eff_fbo, uint64_t eff_gen, GLenum rb,
                             GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLint align,
                             const void *src_pixels, size_t data_bytes)
{
    int i, victim = -1, empty_slot = -1, oldest_slot = 0;
    uint64_t oldest = ~0ULL;
    size_t old_cap;
    struct rpix_cache_slot *s;
    if (!eff_gen || !src_pixels || data_bytes == 0 || data_bytes > RPIX_SLOT_MAX_BYTES || data_bytes > RPIX_TOTAL_MAX_BYTES)
        return;
    EnterCriticalSection(&rpix_lock);
    for (i = 0; i < RPIX_CACHE_SLOTS; i++)
    {
        struct rpix_cache_slot *cur = &rpix_slots[i];
        if (cur->eff_gen != 0 && cur->rc == rc && cur->eff_fbo == eff_fbo && cur->eff_gen != eff_gen)
            rpix_slot_free_locked(cur);
        if (cur->eff_gen != 0 && cur->rc == rc && cur->dc == dc && cur->eff_fbo == eff_fbo &&
            cur->read_buf == rb && cur->x == x && cur->y == y && cur->w == w && cur->h == h &&
            cur->format == fmt && cur->align == align)
        {
            victim = i;
        }
        else if (!cur->data || cur->eff_gen == 0)
        {
            if (empty_slot < 0) empty_slot = i;
        }
        else if (cur->lru < oldest)
        {
            oldest = cur->lru;
            oldest_slot = i;
        }
    }
    if (victim < 0) victim = (empty_slot >= 0) ? empty_slot : oldest_slot;
    s = &rpix_slots[victim];
    if (s->cap > data_bytes * 2 && s->cap > (1024u * 1024u))
        rpix_slot_free_locked(s);
    while (rpix_total_bytes - s->cap + data_bytes > RPIX_TOTAL_MAX_BYTES)
    {
        int ev = -1;
        uint64_t ev_oldest = ~0ULL;
        for (i = 0; i < RPIX_CACHE_SLOTS; i++)
        {
            if (i == victim || !rpix_slots[i].data) continue;
            if (rpix_slots[i].lru < ev_oldest) { ev_oldest = rpix_slots[i].lru; ev = i; }
        }
        if (ev < 0) break;
        rpix_slot_free_locked(&rpix_slots[ev]);
    }
    old_cap = s->cap;
    if (s->cap < data_bytes)
    {
        BYTE *nb = realloc(s->data, data_bytes);
        if (!nb) { LeaveCriticalSection(&rpix_lock); return; }
        s->data = nb;
        s->cap = data_bytes;
        rpix_total_bytes += data_bytes - old_cap;
    }
    if (!s->eff_gen) rpix_used_slots++;
    memcpy(s->data, src_pixels, data_bytes);
    s->rc = rc;
    s->dc = dc;
    s->eff_fbo = eff_fbo;
    s->eff_gen = eff_gen;
    s->read_buf = rb;
    s->x = x; s->y = y; s->w = w; s->h = h;
    s->format = fmt;
    s->align = align;
    s->data_bytes = data_bytes;
    s->lru = ++rpix_lru_clock;
    LeaveCriticalSection(&rpix_lock);
}

struct id_set
{
    GLuint *ids;
    int count, cap;
};

static struct id_set fbo_scaled, rb_scaled, tex_scaled;

static BOOL id_set_has(const struct id_set *s, GLuint id)
{
    int i;
    if (!id) return FALSE;
    EnterCriticalSection(&lock);
    for (i = 0; i < s->count; i++)
        if (s->ids[i] == id) { LeaveCriticalSection(&lock); return TRUE; }
    LeaveCriticalSection(&lock);
    return FALSE;
}

static void id_set_set(struct id_set *s, GLuint id, BOOL on)
{
    int i;
    if (!id) return;
    EnterCriticalSection(&lock);
    for (i = 0; i < s->count; i++)
    {
        if (s->ids[i] == id)
        {
            if (!on) s->ids[i] = s->ids[--s->count];
            LeaveCriticalSection(&lock);
            return;
        }
    }
    if (on)
    {
        if (s->count == s->cap)
        {
            int ncap = s->cap ? s->cap * 2 : 32;
            GLuint *n = realloc(s->ids, (size_t)ncap * sizeof(GLuint));
            if (n) { s->ids = n; s->cap = ncap; }
        }
        if (s->count < s->cap) s->ids[s->count++] = id;
    }
    LeaveCriticalSection(&lock);
}

static struct gl_scale_state *cur_glstate(void)
{
    struct gl_scale_state *st;
    if (tls_glstate == TLS_OUT_OF_INDEXES) return NULL;
    st = TlsGetValue(tls_glstate);
    if (!st && (st = calloc(1, sizeof(*st)))) TlsSetValue(tls_glstate, st);
    return st;
}

static BOOL is_helper_hwnd(HWND h)
{
    struct memdc *m;
    if (!h) return FALSE;
    EnterCriticalSection(&lock);
    for (m = memdcs; m; m = m->next)
        if (m->wnd == h) { LeaveCriticalSection(&lock); return TRUE; }
    LeaveCriticalSection(&lock);
    return FALSE;
}

static BOOL is_scaled_hwnd(HWND h)
{
    return vp_scale_half && h && !is_helper_hwnd(h);
}

static BOOL is_scaled_ctx(void)
{
    return vp_scale_half && r_GetCurrentContext && r_GetCurrentContext() != NULL && current_md() == NULL;
}

static BOOL fbo_is_scaled(GLuint fb)
{
    return is_scaled_ctx() && (fb == 0 || id_set_has(&fbo_scaled, fb));
}

static BOOL WINAPI mesa_GetClientRect(HWND hwnd, RECT *rc)
{
    BOOL ok = (orig_GetClientRect ? orig_GetClientRect : GetClientRect)(hwnd, rc);
    if (ok && rc && is_scaled_hwnd(hwnd))
    {
        int w = rc->right - rc->left, h = rc->bottom - rc->top;
        if (w > 0) rc->right = rc->left + ((w + 1) >> 1);
        if (h > 0) rc->bottom = rc->top + ((h + 1) >> 1);
    }
    return ok;
}

/* ---- Full-content SSE2 streaming hash (shared by memdc tile hashing and StretchDIBits dup check) ---- */
static inline uint64_t fmix64(uint64_t k)
{
    k ^= k >> 30;
    k *= 0xbf58476d1ce4e5b9ULL;
    k ^= k >> 27;
    k *= 0x94d049bb133111ebULL;
    k ^= k >> 31;
    return k;
}

struct sse2_hash_acc
{
    __m128i v0, v1;
    uint64_t tail;
};

static inline void hash_acc_init(struct sse2_hash_acc *a, uint64_t seed0, uint64_t seed1)
{
    a->v0 = _mm_set_epi64x((long long)(seed0 ^ 0x9e3779b97f4a7c15ULL), (long long)seed0);
    a->v1 = _mm_set_epi64x((long long)(seed1 ^ 0xbf58476d1ce4e5b9ULL), (long long)seed1);
    a->tail = seed0 ^ seed1 ^ 0x94d049bb133111ebULL;
}

static inline __m128i sse2_mix128(__m128i v, __m128i d)
{
    const __m128i k0 = _mm_set1_epi32((int)0x9E3779B1u);
    const __m128i k1 = _mm_set1_epi32((int)0x85EBCA77u);
    __m128i x = _mm_xor_si128(v, d);
    __m128i m0 = _mm_mul_epu32(x, k0);
    __m128i m1 = _mm_mul_epu32(_mm_shuffle_epi32(x, _MM_SHUFFLE(2, 3, 0, 1)), k1);
    __m128i y = _mm_xor_si128(m0, _mm_shuffle_epi32(m1, _MM_SHUFFLE(2, 3, 0, 1)));
    y = _mm_xor_si128(y, _mm_srli_epi64(y, 29));
    return _mm_add_epi64(y, _mm_shuffle_epi32(d, _MM_SHUFFLE(1, 0, 3, 2)));
}

static void hash_acc_feed_sse2(struct sse2_hash_acc *a, const BYTE *p, size_t nbytes)
{
    const uint64_t prime = 1099511628211ULL;
    __m128i v0 = a->v0, v1 = a->v1;
    uint64_t tail = a->tail;
    while (nbytes >= 32)
    {
        __m128i d0 = _mm_loadu_si128((const __m128i *)p);
        __m128i d1 = _mm_loadu_si128((const __m128i *)(p + 16));
        v0 = sse2_mix128(v0, d0);
        v1 = sse2_mix128(v1, d1);
        p += 32;
        nbytes -= 32;
    }
    if (nbytes >= 16)
    {
        __m128i d0 = _mm_loadu_si128((const __m128i *)p);
        v0 = sse2_mix128(v0, d0);
        p += 16;
        nbytes -= 16;
    }
    if (nbytes >= 8)
    {
        uint64_t q;
        memcpy(&q, p, 8);
        tail = (tail ^ q) * prime;
        p += 8;
        nbytes -= 8;
    }
    if (nbytes >= 4)
    {
        uint32_t d;
        memcpy(&d, p, 4);
        tail = (tail ^ d) * prime;
        p += 4;
        nbytes -= 4;
    }
    while (nbytes--)
    {
        tail = (tail ^ *p++) * prime;
    }
    a->v0 = v0;
    a->v1 = v1;
    a->tail = tail;
}

static inline uint64_t hash_acc_finish(const struct sse2_hash_acc *a)
{
    const uint64_t prime = 1099511628211ULL;
    uint64_t lo0 = (uint64_t)_mm_cvtsi128_si64(a->v0);
    uint64_t hi0 = (uint64_t)_mm_cvtsi128_si64(_mm_srli_si128(a->v0, 8));
    uint64_t lo1 = (uint64_t)_mm_cvtsi128_si64(a->v1);
    uint64_t hi1 = (uint64_t)_mm_cvtsi128_si64(_mm_srli_si128(a->v1, 8));
    uint64_t h = a->tail ^ fmix64(lo0 ^ 0x243f6a8885a308d3ULL);
    h = (h ^ fmix64(hi0 ^ 0x13198a2e03707344ULL)) * prime;
    h = (h ^ fmix64(lo1 ^ 0xa4093822299f31d0ULL)) * prime;
    h = (h ^ fmix64(hi1 ^ 0x082efa98ec4e6c89ULL)) * prime;
    return fmix64(h);
}

static struct {
    HDC hdc;
    int xd, yd, dw, dh, xs, ys, sw, sh, bpp;
    BOOL top_down;
    uint64_t hash;
    BOOL valid;
} dup_cache[8];
static int dup_next;

static BOOL hash_dib_rect_full(const BYTE *bits, const BITMAPINFOHEADER *bih,
                               int xSrc, int ySrc, int SrcWidth, int SrcHeight,
                               int bpp, BOOL top_down, uint64_t *out_hash)
{
    int dib_w = bih->biWidth;
    int dib_h = bih->biHeight < 0 ? -bih->biHeight : bih->biHeight;
    size_t stride, row_bytes, px_bytes;
    int y, mem_y0;
    struct sse2_hash_acc acc;
    if (dib_w <= 0 || dib_h <= 0 || SrcWidth <= 0 || SrcHeight <= 0) return FALSE;
    if (xSrc < 0 || ySrc < 0 || xSrc > dib_w - SrcWidth || ySrc > dib_h - SrcHeight) return FALSE;
    px_bytes = (size_t)(bpp >> 3);
    stride = (((size_t)dib_w * (size_t)bpp + 31u) >> 5) << 2;
    row_bytes = (size_t)SrcWidth * px_bytes;
    mem_y0 = top_down ? (dib_h - ySrc - SrcHeight) : ySrc;
    hash_acc_init(&acc,
                  ((uint64_t)(unsigned)SrcWidth << 32) ^ (uint64_t)(unsigned)SrcHeight ^ (uint64_t)(top_down ? 1u : 0u),
                  ((uint64_t)(unsigned)bpp << 32) ^ (uint64_t)row_bytes);
    for (y = 0; y < SrcHeight; y++)
    {
        const BYTE *row = bits + (size_t)(mem_y0 + y) * stride + (size_t)xSrc * px_bytes;
        hash_acc_feed_sse2(&acc, row, row_bytes);
    }
    *out_hash = hash_acc_finish(&acc);
    return TRUE;
}

static BOOL check_dup_present(HDC hdc, int xDest, int yDest, int DestWidth, int DestHeight,
                              int xSrc, int ySrc, int SrcWidth, int SrcHeight,
                              const VOID *lpBits, const BITMAPINFO *lpbmi)
{
    int bpp, i, slot = -1;
    BOOL top_down;
    uint64_t h = 0;
    if (!skip_dup || !lpBits || !lpbmi || SrcWidth <= 0 || SrcHeight <= 0) return FALSE;
    if (lpbmi->bmiHeader.biCompression != BI_RGB) return FALSE;
    bpp = lpbmi->bmiHeader.biBitCount;
    if (bpp != 24 && bpp != 32) return FALSE;
    top_down = (lpbmi->bmiHeader.biHeight < 0);
    if (!hash_dib_rect_full((const BYTE *)lpBits, &lpbmi->bmiHeader,
                            xSrc, ySrc, SrcWidth, SrcHeight, bpp, top_down, &h))
        return FALSE;
    EnterCriticalSection(&lock);
    for (i = 0; i < 8; i++)
    {
        if (dup_cache[i].valid && dup_cache[i].hdc == hdc) { slot = i; break; }
    }
    if (slot >= 0 && dup_cache[slot].hash == h &&
        dup_cache[slot].bpp == bpp && dup_cache[slot].top_down == top_down &&
        dup_cache[slot].xd == xDest && dup_cache[slot].yd == yDest &&
        dup_cache[slot].dw == DestWidth && dup_cache[slot].dh == DestHeight &&
        dup_cache[slot].xs == xSrc && dup_cache[slot].ys == ySrc &&
        dup_cache[slot].sw == SrcWidth && dup_cache[slot].sh == SrcHeight)
    {
        LeaveCriticalSection(&lock);
        return TRUE;
    }
    if (slot < 0) { slot = dup_next; dup_next = (dup_next + 1) & 7; }
    dup_cache[slot].hdc = hdc;
    dup_cache[slot].xd = xDest; dup_cache[slot].yd = yDest;
    dup_cache[slot].dw = DestWidth; dup_cache[slot].dh = DestHeight;
    dup_cache[slot].xs = xSrc; dup_cache[slot].ys = ySrc;
    dup_cache[slot].sw = SrcWidth; dup_cache[slot].sh = SrcHeight;
    dup_cache[slot].bpp = bpp;
    dup_cache[slot].top_down = top_down;
    dup_cache[slot].hash = h;
    dup_cache[slot].valid = TRUE;
    LeaveCriticalSection(&lock);
    return FALSE;
}

static int WINAPI mesa_StretchDIBits(HDC hdc, int xDest, int yDest, int DestWidth, int DestHeight,
                                     int xSrc, int ySrc, int SrcWidth, int SrcHeight,
                                     const VOID *lpBits, const BITMAPINFO *lpbmi, UINT iUsage, DWORD rop)
{
    HWND hwnd = (vp_scale_half && hdc) ? WindowFromDC(hdc) : NULL;
    RECT rc;
    LARGE_INTEGER t0, t1;
    int ret;
    if (is_scaled_hwnd(hwnd) && (orig_GetClientRect ? orig_GetClientRect : GetClientRect)(hwnd, &rc))
    {
        int realW = rc.right - rc.left, realH = rc.bottom - rc.top;
        int halfW = (realW + 1) >> 1, halfH = (realH + 1) >> 1;
        SetStretchBltMode(hdc, COLORONCOLOR);
        if (xDest == 0 && yDest == 0 && DestWidth == halfW && DestHeight == halfH)
        {
            DestWidth = realW;
            DestHeight = realH;
        }
        else if (halfW > 0 && halfH > 0)
        {
            xDest = (xDest * realW) / halfW;
            yDest = (yDest * realH) / halfH;
            DestWidth = (DestWidth * realW + halfW - 1) / halfW;
            DestHeight = (DestHeight * realH + halfH - 1) / halfH;
        }
    }
    if (skip_dup && rop == SRCCOPY &&
        check_dup_present(hdc, xDest, yDest, DestWidth, DestHeight, xSrc, ySrc, SrcWidth, SrcHeight, lpBits, lpbmi))
    {
        if (perf)
        {
            InterlockedIncrement(&perf_dup_skipped);
            perf_tick();
        }
        return SrcHeight;
    }
    if (perf) QueryPerformanceCounter(&t0);
    ret = (orig_StretchDIBits ? orig_StretchDIBits : StretchDIBits)(
        hdc, xDest, yDest, DestWidth, DestHeight, xSrc, ySrc, SrcWidth, SrcHeight, lpBits, lpbmi, iUsage, rop);
    if (perf)
    {
        QueryPerformanceCounter(&t1);
        InterlockedIncrement(&perf_stretch_calls);
        if (SrcWidth > 0 && SrcHeight > 0)
            InterlockedExchangeAdd64(&perf_stretch_pixels, (LONGLONG)SrcWidth * (LONGLONG)SrcHeight);
        InterlockedExchangeAdd64(&perf_stretch_qpc, t1.QuadPart - t0.QuadPart);
        perf_tick();
    }
    return ret;
}

static BOOL setup_backend_hooks(void)
{
    static int done;
    BYTE *b;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (done || (!vp_scale_half && !perf && !skip_dup)) return TRUE;
    b = (BYTE *)GetModuleHandleW(L"libgallium_wgl.dll");
    if (!b) return FALSE;
    done = 1;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); dd->VirtualAddress && imp->Name; imp++)
    {
        const char *dll = (const char *)(b + imp->Name);
        int is_u32 = !_stricmp(dll, "user32.dll"), is_g32 = !_stricmp(dll, "gdi32.dll");
        IMAGE_THUNK_DATA *name, *iat;
        if (!is_u32 && !is_g32) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (vp_scale_half && is_u32 && !strcmp(fn, "GetClientRect"))
            {
                if (VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt))
                {
                    orig_GetClientRect = (void *)iat->u1.Function;
                    iat->u1.Function = (ULONG_PTR)mesa_GetClientRect;
                    VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
                    TRACE("mesa_hooks: redirected libgallium_wgl!GetClientRect\n");
                }
            }
            else if (is_g32 && !strcmp(fn, "StretchDIBits"))
            {
                if (VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt))
                {
                    orig_StretchDIBits = (void *)iat->u1.Function;
                    iat->u1.Function = (ULONG_PTR)mesa_StretchDIBits;
                    VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
                    TRACE("mesa_hooks: redirected libgallium_wgl!StretchDIBits\n");
                }
            }
        }
    }
    return TRUE;
}

/* ---- Process exit (docs/exit-hang.md) ----
 * Solid Edge cleans up its OpenGL contexts in static destructors, i.e. only during DLL_PROCESS_DETACH of
 * render.dll (JRC::~JRC -> uglDeleteContext -> wglMakeCurrent(NULL, NULL)). By that point ExitProcess has already
 * terminated all other threads, including the OpenGL backend's worker threads (e.g. flush queues). Flushing
 * when detaching the context then waits in cnd_wait on a thread that no longer exists: Edge.exe hangs forever.
 * Backends typically skip cleanup at process exit for this exact reason (DllMain with lpReserved != NULL).
 * Remedy: once ntdll reports process shutdown (RtlDllShutdownInProgress), no further calls are forwarded to the backend.
 * wgl* calls report success, and the thread's GL dispatch table is set to a no-op table (when available) so that directly
 * forwarded gl* functions also do nothing. An FLS callback does this right at the start of process exit (ntdll
 * invokes it in LdrShutdownProcess before any DllMain calls). Memory, graphics resources, and windows are freed
 * by the OS when the process exits. Disable with: MEMDC_GL_EXIT=0. */
static BOOL exit_fix = TRUE;
static BOOLEAN (WINAPI *p_RtlDllShutdownInProgress)(void);
static void (*p_glapi_set_dispatch)(void *);
static void (*p_glapi_set_context)(void *);
static DWORD fls_exit = FLS_OUT_OF_INDEXES;

static BOOL process_exiting(void)
{
    return exit_fix && p_RtlDllShutdownInProgress && p_RtlDllShutdownInProgress();
}

/* Detach this thread's GL from the backend without calling into it (when glapi thread pointers are present). */
static void detach_gl(const char *where)
{
    static LONG reported;
    if (p_glapi_set_dispatch) p_glapi_set_dispatch(NULL);   /* NULL = no-op table */
    if (p_glapi_set_context) p_glapi_set_context(NULL);
    set_current_md(NULL);
    if (!InterlockedExchange(&reported, 1)) TRACE("Process exit (%s): GL detached from backend, skipping cleanup calls\n", where);
}

/* TRUE: process is exiting, do not forward call to the backend (GL is then already detached). */
static BOOL at_process_exit(const char *where)
{
    if (!process_exiting()) return FALSE;
    detach_gl(where);
    return TRUE;
}

static void WINAPI fls_exit_cb(void *data)
{
    if (data && process_exiting()) detach_gl("FLS");
}

static void prepare_process_exit(void)
{
    const char *e = getenv("MEMDC_GL_EXIT");
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"), glapi = GetModuleHandleW(L"libglapi.dll");
    exit_fix = !(e && *e == '0');
    if (!exit_fix) return;
    p_RtlDllShutdownInProgress = (void *)GetProcAddress(ntdll, "RtlDllShutdownInProgress");
    if (!glapi) glapi = GetModuleHandleW(L"libgallium_wgl.dll");   /* newer Mesa builds without libglapi.dll */
    if (glapi)
    {
        p_glapi_set_dispatch = (void *)GetProcAddress(glapi, "_glapi_set_dispatch");
        p_glapi_set_context = (void *)GetProcAddress(glapi, "_glapi_set_context");
    }
    fls_exit = FlsAlloc(fls_exit_cb);
    TRACE("Process-exit guard: RtlDllShutdownInProgress %p, _glapi_set_dispatch %p, FLS %lu\n",
          p_RtlDllShutdownInProgress, p_glapi_set_dispatch, (unsigned long)fls_exit);
}

/* ---- Serialize ntdll!NtFlushProcessWriteBuffers (MEMDC_GL_FLUSH_WB=0 disables) ----
 * Native Microsoft concrt140.dll invokes FlushProcessWriteBuffers() concurrently from ~15 worker threads.
 * MetalSharp Wine's macOS ntdll.so:_NtFlushProcessWriteBuffers walks all Mach threads calling
 * thread_get_register_pointer_values() -> thread_get_state() without a mutex, which deadlocks Rosetta 2
 * when two threads enter simultaneously (hanging Edge.exe on exit after opening a Part). */
static BOOL flush_wb_fix = TRUE;
static CRITICAL_SECTION flush_wb_cs;
static void (WINAPI *orig_NtFlushProcessWriteBuffers)(void);

static void WINAPI serialized_NtFlushProcessWriteBuffers(void)
{
    if (process_exiting())
        return;
    EnterCriticalSection(&flush_wb_cs);
    if (!process_exiting() && orig_NtFlushProcessWriteBuffers)
        orig_NtFlushProcessWriteBuffers();
    LeaveCriticalSection(&flush_wb_cs);
}

static void install_flush_wb_fix(void)
{
    const char *e = getenv("MEMDC_GL_FLUSH_WB");
    HMODULE ntdll;
    unsigned char *fn, *tramp;
    unsigned char patch[12];
    DWORD old_prot;
    if (e && *e == '0')
    {
        flush_wb_fix = FALSE;
        return;
    }
    ntdll = GetModuleHandleA("ntdll.dll");
    fn = ntdll ? (unsigned char *)GetProcAddress(ntdll, "NtFlushProcessWriteBuffers") : NULL;
    if (!fn ||
        !(fn[0] == 0x4C && fn[1] == 0x8B && fn[2] == 0xD1 && fn[3] == 0xB8 &&
          fn[8] == 0xF6 && fn[9] == 0x04 && fn[10] == 0x25 && fn[11] == 0x08 &&
          fn[12] == 0x03 && fn[13] == 0xFE && fn[14] == 0x7F && fn[15] == 0x01 &&
          fn[18] == 0x0F && fn[19] == 0x05 && fn[20] == 0xC3 && fn[31] == 0xC3))
    {
        fprintf(stderr, "memdc_gl: NtFlushProcessWriteBuffers signature mismatch (%p), skipping fix\n", fn);
        return;
    }
    tramp = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp)
    {
        if (debug)
            fprintf(stderr, "memdc_gl: NtFlushProcessWriteBuffers VirtualAlloc failed\n");
        return;
    }
    InitializeCriticalSection(&flush_wb_cs);
    memcpy(tramp, fn, 32);
    FlushInstructionCache(GetCurrentProcess(), tramp, 32);
    orig_NtFlushProcessWriteBuffers = (void (WINAPI *)(void))tramp;

    patch[0] = 0x48;
    patch[1] = 0xB8;
    *(void **)(patch + 2) = (void *)serialized_NtFlushProcessWriteBuffers;
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old_prot))
    {
        if (debug)
            fprintf(stderr, "memdc_gl: NtFlushProcessWriteBuffers VirtualProtect failed\n");
        return;
    }
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    if (debug)
        fprintf(stderr, "memdc_gl: serialized ntdll!NtFlushProcessWriteBuffers (%p -> %p)\n",
                fn, (void *)serialized_NtFlushProcessWriteBuffers);
}

/* ---- Chunk-grow hook for CXTPImageManagerResource::AllocBitmap (MEMDC_GL_XTP_ATLAS=0 disables) ----
 * Codejock ToolkitPro2410vc170x64U.dll grows its 32-bpp DIB icon strip by +1 icon width per call,
 * copying the entire strip row-by-row on every icon (O(N^2), ~5.5-6.5 s at 192 DPI).
 * Growing in batches (32..256 slots) and pushing extras onto m_arrFree turns startup atlas growth into O(N). */
struct xtp_img_res_info
{
    BOOL bAlpha;
    RECT rc;
    DWORD pad;
    void *pResource;
};
_Static_assert(sizeof(struct xtp_img_res_info) == 0x20, "XTP_IMAGERESOURCE_INFO must be 32 bytes");

static HBITMAP (*xtp_create_dib)(HDC hdc, int cx, int cy, BYTE **bits);
static void (*xtp_set_bitmap)(void *bmp_dc, HBITMAP hbmp);
static void (*xtp_arr_remove_at)(void *arr, INT_PTR index, INT_PTR count);
static void (*xtp_arr_set_at_grow)(void *arr, INT_PTR index, void *elem);
static void *(*xtp_op_new)(size_t sz);
static void (*xtp_op_delete)(void *ptr, size_t sz);

static unsigned char *xtp_decode_rel32(unsigned char *call_site)
{
    int32_t rel = 0;
    memcpy(&rel, call_site + 1, sizeof(rel));
    return call_site + 5 + rel;
}

static void *xtp_alloc_bitmap_chunked(unsigned char *res)
{
    INT_PTR free_cnt = *(INT_PTR *)(res + 0x98);
    if (free_cnt > 0)
    {
        void **free_data = *(void ***)(res + 0x90);
        void *info = free_data[free_cnt - 1];
        xtp_arr_remove_at(res + 0x88, free_cnt - 1, 1);
        xtp_arr_set_at_grow(res + 0x60, *(INT_PTR *)(res + 0x70), info);
        return info;
    }

    int icon_w = *(int *)(res + 0x50);
    int icon_h = *(int *)(res + 0x54);
    int cur_w = *(int *)(res + 0x58);
    HBITMAP old_img = *(HBITMAP *)(res + 0x00);
    HBITMAP old_mask = *(HBITMAP *)(res + 0x08);
    BYTE *old_bits = *(BYTE **)(res + 0x40);
    int batch, new_w = 0, i;
    BYTE *new_bits = NULL;
    HBITMAP new_img = NULL, new_mask = NULL;
    struct xtp_img_res_info *infos[256];

    if (icon_w <= 0 || icon_h <= 0 || cur_w < 0)
        return NULL;

    if (icon_w > 128 || icon_h > 128)
    {
        batch = 1;
    }
    else
    {
        int cur_slots = (cur_w > 0) ? (cur_w / icon_w) : 0;
        batch = (cur_slots < 32) ? 32 : (cur_slots > 256 ? 256 : cur_slots);
        while (batch > 1 && ((INT64)cur_w + (INT64)batch * icon_w) > (0x0fffffffLL / icon_h))
            batch >>= 1;
    }

    for (;;)
    {
        new_w = cur_w + batch * icon_w;
        new_bits = NULL;
        new_img = xtp_create_dib(NULL, new_w, icon_h, &new_bits);
        new_mask = CreateBitmap(new_w, icon_h, 1, 1, NULL);
        if (new_img && new_mask && new_bits)
            break;
        if (new_img) DeleteObject(new_img);
        if (new_mask) DeleteObject(new_mask);
        new_img = NULL;
        new_mask = NULL;
        new_bits = NULL;
        if (batch > 1)
        {
            batch = 1;
            continue;
        }
        return NULL;
    }

    for (i = 0; i < batch; i++)
    {
        infos[i] = (struct xtp_img_res_info *)xtp_op_new(sizeof(struct xtp_img_res_info));
        if (!infos[i])
        {
            while (i-- > 0)
                xtp_op_delete(infos[i], sizeof(struct xtp_img_res_info));
            DeleteObject(new_img);
            DeleteObject(new_mask);
            return NULL;
        }
    }

    if (old_img || old_mask)
    {
        if (cur_w > 0 && old_bits)
        {
            size_t old_stride = (size_t)cur_w * 4;
            size_t new_stride = (size_t)new_w * 4;
            int y;
            for (y = 0; y < icon_h; y++)
                memcpy(new_bits + (size_t)y * new_stride, old_bits + (size_t)y * old_stride, old_stride);
        }
        if (old_mask)
        {
            xtp_set_bitmap(res + 0x10, new_mask);
            DrawStateW(*(HDC *)(res + 0x18), NULL, NULL, (LPARAM)old_mask, 0, 0, 0, 0, 0, DST_BITMAP);
            xtp_set_bitmap(res + 0x10, NULL);
        }
        if (old_img) DeleteObject(old_img);
        if (old_mask) DeleteObject(old_mask);
    }

    *(HBITMAP *)(res + 0x00) = new_img;
    *(HBITMAP *)(res + 0x08) = new_mask;
    *(BYTE **)(res + 0x40) = new_bits;
    *(int *)(res + 0x58) = new_w;

    for (i = 0; i < batch; i++)
    {
        infos[i]->bAlpha = 0;
        infos[i]->rc.left = cur_w + i * icon_w;
        infos[i]->rc.top = 0;
        infos[i]->rc.right = cur_w + (i + 1) * icon_w;
        infos[i]->rc.bottom = icon_h;
        infos[i]->pad = 0;
        infos[i]->pResource = res;
    }

    xtp_arr_set_at_grow(res + 0x60, *(INT_PTR *)(res + 0x70), infos[0]);
    for (i = batch - 1; i >= 1; i--)
        xtp_arr_set_at_grow(res + 0x88, *(INT_PTR *)(res + 0x98), infos[i]);
    return infos[0];
}

static void install_xtp_atlas_fix(void)
{
    static volatile LONG xtp_atlas_done;
    static const unsigned char alloc_sig[20] = {
        0x40, 0x53, 0x57, 0x48, 0x83, 0xEC, 0x68, 0x48,
        0x8B, 0x81, 0x98, 0x00, 0x00, 0x00, 0x48, 0x8B,
        0xD9, 0x48, 0x85, 0xC0
    };
    const char *e = getenv("MEMDC_GL_XTP_ATLAS");
    HMODULE xtp;
    unsigned char *alloc_fn, *remove_all_fn, patch[12];
    DWORD old_prot;

    if (e && *e == '0')
        return;
    if (InterlockedCompareExchange(&xtp_atlas_done, 0, 0))
        return;
    xtp = GetModuleHandleA("ToolkitPro2410vc170x64U.dll");
    if (!xtp)
        return;
    if (InterlockedCompareExchange(&xtp_atlas_done, 1, 0) != 0)
        return;

    alloc_fn = (unsigned char *)GetProcAddress(xtp,
        "?AllocBitmap@CXTPImageManagerResource@@AEAAPEAUXTP_IMAGERESOURCE_INFO@@XZ");
    remove_all_fn = (unsigned char *)GetProcAddress(xtp,
        "?RemoveAll@CXTPImageManagerResource@@AEAAXXZ");
    xtp_create_dib = (HBITMAP (*)(HDC, int, int, BYTE **))GetProcAddress(xtp,
        "?Create32BPPDIBSection@CXTPImageManager@@SAPEAUHBITMAP__@@PEAUHDC__@@HHPEAPEAE@Z");
    xtp_set_bitmap = (void (*)(void *, HBITMAP))GetProcAddress(xtp,
        "?SetBitmap@CXTPBitmapDC@@QEAAXPEAUHBITMAP__@@@Z");

    if (!alloc_fn || !remove_all_fn || !xtp_create_dib || !xtp_set_bitmap)
    {
        fprintf(stderr, "memdc_gl: ToolkitPro AllocBitmap exports missing, skipping atlas fix\n");
        return;
    }

    if (memcmp(alloc_fn, alloc_sig, sizeof(alloc_sig)) != 0 ||
        alloc_fn[0x44] != 0xE8 || alloc_fn[0x54] != 0xE8 || alloc_fn[0xA2] != 0xE8 ||
        !(alloc_fn[0xE1] == 0xB9 && alloc_fn[0xE2] == 0x20 && alloc_fn[0xE3] == 0x00 &&
          alloc_fn[0xE4] == 0x00 && alloc_fn[0xE5] == 0x00 && alloc_fn[0xE6] == 0xE8) ||
        alloc_fn[0x20D] != 0xE8 ||
        !(remove_all_fn[0x39] == 0xBA && remove_all_fn[0x3A] == 0x20 && remove_all_fn[0x3B] == 0x00 &&
          remove_all_fn[0x3C] == 0x00 && remove_all_fn[0x3D] == 0x00 && remove_all_fn[0x42] == 0xE8))
    {
        fprintf(stderr, "memdc_gl: ToolkitPro AllocBitmap signature mismatch, skipping atlas fix\n");
        return;
    }

    if (xtp_decode_rel32(alloc_fn + 0xA2) != (unsigned char *)xtp_create_dib ||
        xtp_decode_rel32(alloc_fn + 0x20D) != (unsigned char *)xtp_set_bitmap)
    {
        fprintf(stderr, "memdc_gl: ToolkitPro AllocBitmap helper cross-check failed, skipping atlas fix\n");
        return;
    }

    xtp_arr_remove_at = (void (*)(void *, INT_PTR, INT_PTR))xtp_decode_rel32(alloc_fn + 0x44);
    xtp_arr_set_at_grow = (void (*)(void *, INT_PTR, void *))xtp_decode_rel32(alloc_fn + 0x54);
    xtp_op_new = (void *(*)(size_t))xtp_decode_rel32(alloc_fn + 0xE6);
    xtp_op_delete = (void (*)(void *, size_t))xtp_decode_rel32(remove_all_fn + 0x42);

    patch[0] = 0x48;
    patch[1] = 0xB8;
    *(void **)(patch + 2) = (void *)xtp_alloc_bitmap_chunked;
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    if (!VirtualProtect(alloc_fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old_prot))
    {
        if (debug)
            fprintf(stderr, "memdc_gl: ToolkitPro AllocBitmap VirtualProtect failed\n");
        return;
    }
    memcpy(alloc_fn, patch, sizeof(patch));
    VirtualProtect(alloc_fn, sizeof(patch), old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), alloc_fn, sizeof(patch));
    if (debug)
        fprintf(stderr, "memdc_gl: installed CXTPImageManagerResource::AllocBitmap chunk-grow hook (%p -> %p)\n",
                alloc_fn, (void *)xtp_alloc_bitmap_chunked);
}

/* ---- ToolkitPro task-panel animation / WM_PRINT preview elimination (MEMDC_GL_XTP_FAST_PANEL=0 disables) ---- */
static int (*xtp_cbitmap_delete_obj)(void *cbitmap);
static void (*xtp_enable_anim_tail)(void *panel, int a, int b);

static void xtp_get_preview_bitmap_noop(void *self, void *wnd, void *bmp)
{
    (void)self; (void)wnd;
    if (perf || perf_ui) InterlockedIncrement(&perf_xtp_prev);
    if (bmp && xtp_cbitmap_delete_obj) xtp_cbitmap_delete_obj(bmp);
}

static void xtp_set_animation_off(unsigned char *panel, int anim)
{
    (void)anim;
    if (!panel) return;
    *(int *)(panel + 0x234) = 1; /* xtpTaskPanelAnimationNo */
    *(int *)(panel + 0x230) = 0; /* m_bAnimation = FALSE */
}

static void xtp_enable_animation_off(unsigned char *panel, int enable)
{
    unsigned char *anim_obj;
    (void)enable;
    if (!panel) return;
    anim_obj = *(unsigned char **)(panel + 0x1C8);
    if (anim_obj) *(int *)(anim_obj + 0x28) = 0;
    if (xtp_enable_anim_tail) xtp_enable_anim_tail(panel, 0, 0);
}

static BOOL write_abs_jmp(unsigned char *target, void *detour)
{
    unsigned char patch[12];
    DWORD old_prot;
    patch[0] = 0x48;
    patch[1] = 0xB8;
    *(void **)(patch + 2) = detour;
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    if (!VirtualProtect(target, sizeof(patch), PAGE_EXECUTE_READWRITE, &old_prot))
        return FALSE;
    memcpy(target, patch, sizeof(patch));
    VirtualProtect(target, sizeof(patch), old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(patch));
    return TRUE;
}

static void install_xtp_panel_fix(void)
{
    static volatile LONG xtp_panel_done;
    static const unsigned char gpb_sig[23] = {
        0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41,
        0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0xF0,
        0x48, 0x81, 0xEC, 0x10, 0x01, 0x00, 0x00
    };
    static const unsigned char sa_sig[16] = {
        0x89, 0x91, 0x34, 0x02, 0x00, 0x00, 0x4C, 0x8D,
        0x81, 0x30, 0x02, 0x00, 0x00, 0x85, 0xD2, 0x75
    };
    static const unsigned char ea_sig[16] = {
        0x48, 0x8B, 0x81, 0xC8, 0x01, 0x00, 0x00, 0x45,
        0x33, 0xC0, 0x89, 0x50, 0x28, 0x33, 0xD2, 0xE9
    };
    HMODULE xtp;
    unsigned char *gpb_fn, *sa_fn, *ea_fn;

    if (!xtp_fast_panel)
        return;
    if (InterlockedCompareExchange(&xtp_panel_done, 0, 0))
        return;
    xtp = GetModuleHandleA("ToolkitPro2410vc170x64U.dll");
    if (!xtp)
        return;
    if (InterlockedCompareExchange(&xtp_panel_done, 1, 0) != 0)
        return;

    gpb_fn = (unsigned char *)GetProcAddress(xtp,
        "?GetPreviewBitmap@CXTPTaskPanelGroupItem@@AEAAXPEAVCWnd@@AEAVCBitmap@@@Z");
    sa_fn = (unsigned char *)GetProcAddress(xtp,
        "?SetAnimation@CXTPTaskPanel@@QEAAXW4XTPTaskPanelAnimation@@@Z");
    ea_fn = (unsigned char *)GetProcAddress(xtp,
        "?EnableAnimation@CXTPTaskPanel@@QEAAXH@Z");

    if (gpb_fn && memcmp(gpb_fn, gpb_sig, sizeof(gpb_sig)) == 0 &&
        gpb_fn[0x2E] == 0x49 && gpb_fn[0x2F] == 0x8B && gpb_fn[0x30] == 0xC8 && gpb_fn[0x31] == 0xE8)
    {
        xtp_cbitmap_delete_obj = (int (*)(void *))xtp_decode_rel32(gpb_fn + 0x31);
        if (write_abs_jmp(gpb_fn, (void *)xtp_get_preview_bitmap_noop) && debug)
            fprintf(stderr, "memdc_gl: hooked CXTPTaskPanelGroupItem::GetPreviewBitmap (%p)\n", gpb_fn);
    }
    else
    {
        fprintf(stderr, "memdc_gl: ToolkitPro GetPreviewBitmap signature mismatch, skipping\n");
    }

    if (sa_fn && memcmp(sa_fn, sa_sig, sizeof(sa_sig)) == 0)
    {
        if (write_abs_jmp(sa_fn, (void *)xtp_set_animation_off) && debug)
            fprintf(stderr, "memdc_gl: hooked CXTPTaskPanel::SetAnimation (%p)\n", sa_fn);
    }
    else
    {
        fprintf(stderr, "memdc_gl: ToolkitPro SetAnimation signature mismatch, skipping\n");
    }

    if (ea_fn && memcmp(ea_fn, ea_sig, sizeof(ea_sig)) == 0)
    {
        xtp_enable_anim_tail = (void (*)(void *, int, int))xtp_decode_rel32(ea_fn + 0x0F);
        if (write_abs_jmp(ea_fn, (void *)xtp_enable_animation_off) && debug)
            fprintf(stderr, "memdc_gl: hooked CXTPTaskPanel::EnableAnimation (%p)\n", ea_fn);
    }
    else
    {
        fprintf(stderr, "memdc_gl: ToolkitPro EnableAnimation signature mismatch, skipping\n");
    }
}

/* Record the thread for the FLS callback (only threads that ever made a context current). */
static void track_exit_thread(void)
{
    if (fls_exit != FLS_OUT_OF_INDEXES && !FlsGetValue(fls_exit)) FlsSetValue(fls_exit, (void *)1);
}

/* Size of the bitmap selected into the memory DC (1x1 if none is selected). */
static void bitmap_size(HDC hdc, int *w, int *h)
{
    BITMAP bm;
    HGDIOBJ obj = GetCurrentObject(hdc, OBJ_BITMAP);
    *w = *h = 1;
    if (obj && GetObjectW(obj, sizeof(bm), &bm))
    {
        *w = bm.bmWidth > 0 ? bm.bmWidth : 1;
        *h = bm.bmHeight > 0 ? bm.bmHeight : 1;
    }
}

/* For memory DCs: rewrite requested format to a window format (backend does not support bitmap formats). */
static void to_window_pfd(PIXELFORMATDESCRIPTOR *pfd)
{
    pfd->dwFlags &= ~(BITMAP_FLAGS | PFD_GENERIC_ACCELERATED | PFD_DOUBLEBUFFER_DONTCARE | PFD_STEREO);
    pfd->dwFlags |= PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
    pfd->cAuxBuffers = 0;
}

static int default_format(HDC hdc)
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1 };
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    return r_ChoosePixelFormat(hdc, &pfd);
}

static LRESULT CALLBACK helper_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) { ValidateRect(hwnd, NULL); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static ATOM helper_class(void)
{
    static ATOM atom;
    if (!atom)
    {
        WNDCLASSW wc = { 0 };
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = helper_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"MemDcGLHelper";
        atom = RegisterClassW(&wc);
    }
    return atom;
}

/* Create helper window or resize it to the current bitmap size. */
static BOOL ensure_helper(struct memdc *md)
{
    PIXELFORMATDESCRIPTOR pfd;
    int w, h;

    bitmap_size(md->hdc, &w, &h);
    if (md->wnd)
    {
        if (w != md->w || h != md->h)
        {
            SetWindowPos(md->wnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            md->w = w;
            md->h = h;
            TRACE("Helper window %p -> %dx%d\n", md->wnd, w, h);
        }
        return TRUE;
    }
    if (!helper_class()) return FALSE;
    md->wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"MemDcGLHelper", L"", WS_POPUP,
                              -32000, -32000, w, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!md->wnd) return FALSE;
    md->wdc = GetDC(md->wnd);
    md->w = w;
    md->h = h;
    if (md->fmt <= 0) md->fmt = default_format(md->wdc);
    memset(&pfd, 0, sizeof(pfd));
    r_DescribePixelFormat(md->wdc, md->fmt, sizeof(pfd), &pfd);
    if (!r_SetPixelFormat(md->wdc, md->fmt, &pfd))
    {
        TRACE("SetPixelFormat(%d) on helper window failed\n", md->fmt);
        return FALSE;
    }
    TRACE("Helper window %p (%dx%d, format %d) for memory DC %p\n", md->wnd, w, h, md->fmt, md->hdc);
    return TRUE;
}

static void (APIENTRY *r_glDrawBuffer)(GLenum);
static void (APIENTRY *r_glDrawPixels)(GLsizei, GLsizei, GLenum, GLenum, const void *);
static void (APIENTRY *r_glEnable)(GLenum);
static void (APIENTRY *r_glDisable)(GLenum);

#define MEMDC_TILE_W 64
#define MEMDC_TILE_H 32

/* Hash every pixel of one tile band [y0, y0 + rows) in linear row-major memory order so hardware prefetching
 * stays sequential across the entire 16 MB DIB while producing exact 2D per-tile fingerprints. */
static void memdc_hash_tile_band(const BYTE *base, int stride, int w, int y0, int rows,
                                 int ntx, int ty, uint64_t *out_hashes)
{
    struct sse2_hash_acc stack_acc[256];
    struct sse2_hash_acc *acc = (ntx <= 256) ? stack_acc : malloc((size_t)ntx * sizeof(*acc));
    int tx, r;
    if (!acc) return;
    for (tx = 0; tx < ntx; tx++)
    {
        uint64_t s0 = ((uint64_t)(unsigned)tx << 32) ^ (uint64_t)(unsigned)ty ^ 0x100000001b3ULL;
        uint64_t s1 = ((uint64_t)(unsigned)rows << 32) ^ (uint64_t)(unsigned)w ^ 0xcbf29ce484222325ULL;
        hash_acc_init(&acc[tx], s0, s1);
    }
    for (r = 0; r < rows; r++)
    {
        const BYTE *row = base + (size_t)(y0 + r) * (size_t)stride;
        for (tx = 0; tx < ntx; tx++)
        {
            int x0 = tx * MEMDC_TILE_W;
            int tw = (x0 + MEMDC_TILE_W <= w) ? MEMDC_TILE_W : (w - x0);
            hash_acc_feed_sse2(&acc[tx], row + (size_t)x0 * 4, (size_t)tw * 4);
        }
    }
    for (tx = 0; tx < ntx; tx++)
        out_hashes[tx] = hash_acc_finish(&acc[tx]);
    if (acc != stack_acc) free(acc);
}

static BOOL memdc_ensure_tile_buf(struct memdc *md, int ntx, int nty)
{
    int nt = ntx * nty;
    if (nt <= 0) return FALSE;
    if (nt > md->n_tiles)
    {
        uint64_t *nh = realloc(md->tile_hashes, (size_t)nt * sizeof(uint64_t));
        if (!nh) return FALSE;
        md->tile_hashes = nh;
        md->n_tiles = nt;
    }
    return TRUE;
}

static void memdc_update_all_tile_hashes(struct memdc *md, const BYTE *base, int stride, int w, int h)
{
    int ntx = (w + MEMDC_TILE_W - 1) / MEMDC_TILE_W;
    int nty = (h + MEMDC_TILE_H - 1) / MEMDC_TILE_H;
    int ty;
    if (!memdc_ensure_tile_buf(md, ntx, nty)) return;
    for (ty = 0; ty < nty; ty++)
    {
        int y0 = ty * MEMDC_TILE_H;
        int rows = (y0 + MEMDC_TILE_H <= h) ? MEMDC_TILE_H : (h - y0);
        memdc_hash_tile_band(base, stride, w, y0, rows, ntx, ty, md->tile_hashes + (size_t)ty * (size_t)ntx);
    }
    md->tile_nx = ntx;
    md->tile_ny = nty;
    md->hash_w = w;
    md->hash_h = h;
    md->seeded_once = TRUE;
}

static void memdc_update_tile_rect_hashes(struct memdc *md, const BYTE *base, int stride, int w, int h,
                                          int x0, int y0, int x1, int y1)
{
    int ntx = md->tile_nx, nty = md->tile_ny;
    int tx0, tx1, ty0, ty1, ty, tx, r;
    struct sse2_hash_acc stack_acc[256];
    struct sse2_hash_acc *acc;
    int span_x;
    if (!md->tile_hashes || ntx <= 0 || nty <= 0) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x1 <= x0 || y1 <= y0) return;
    tx0 = x0 / MEMDC_TILE_W;
    tx1 = (x1 - 1) / MEMDC_TILE_W;
    ty0 = y0 / MEMDC_TILE_H;
    ty1 = (y1 - 1) / MEMDC_TILE_H;
    if (tx1 >= ntx) tx1 = ntx - 1;
    if (ty1 >= nty) ty1 = nty - 1;
    span_x = tx1 - tx0 + 1;
    acc = (span_x <= 256) ? stack_acc : malloc((size_t)span_x * sizeof(*acc));
    if (!acc) return;
    for (ty = ty0; ty <= ty1; ty++)
    {
        int by0 = ty * MEMDC_TILE_H;
        int rows = (by0 + MEMDC_TILE_H <= h) ? MEMDC_TILE_H : (h - by0);
        for (tx = tx0; tx <= tx1; tx++)
        {
            uint64_t s0 = ((uint64_t)(unsigned)tx << 32) ^ (uint64_t)(unsigned)ty ^ 0x100000001b3ULL;
            uint64_t s1 = ((uint64_t)(unsigned)rows << 32) ^ (uint64_t)(unsigned)w ^ 0xcbf29ce484222325ULL;
            hash_acc_init(&acc[tx - tx0], s0, s1);
        }
        for (r = 0; r < rows; r++)
        {
            const BYTE *row = base + (size_t)(by0 + r) * (size_t)stride;
            for (tx = tx0; tx <= tx1; tx++)
            {
                int bx0 = tx * MEMDC_TILE_W;
                int tw = (bx0 + MEMDC_TILE_W <= w) ? MEMDC_TILE_W : (w - bx0);
                hash_acc_feed_sse2(&acc[tx - tx0], row + (size_t)bx0 * 4, (size_t)tw * 4);
            }
        }
        for (tx = tx0; tx <= tx1; tx++)
            md->tile_hashes[(size_t)ty * (size_t)ntx + (size_t)tx] = hash_acc_finish(&acc[tx - tx0]);
    }
    if (acc != stack_acc) free(acc);
}

/* Framebuffer and buffer object functions for the two transfers below (loaded with a context current). */
static struct
{
    int state;   /* 0 = not loaded, 1 = ready, -1 = missing */
    void (APIENTRY *GenTextures)(GLsizei, GLuint *);
    void (APIENTRY *TexParameteri)(GLenum, GLenum, GLint);
    void (APIENTRY *GenFramebuffers)(GLsizei, GLuint *);
    void (APIENTRY *BindFramebuffer)(GLenum, GLuint);
    void (APIENTRY *FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (APIENTRY *CheckFramebufferStatus)(GLenum);
    void (APIENTRY *BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    void (APIENTRY *GenBuffers)(GLsizei, GLuint *);
    void (APIENTRY *BindBuffer)(GLenum, GLuint);
    void (APIENTRY *BufferData)(GLenum, ptrdiff_t, const void *, GLenum);
    void *(APIENTRY *MapBufferRange)(GLenum, ptrdiff_t, ptrdiff_t, GLbitfield);
    GLboolean (APIENTRY *UnmapBuffer)(GLenum);
    void (APIENTRY *DeleteTextures)(GLsizei, const GLuint *);
    void (APIENTRY *DeleteFramebuffers)(GLsizei, const GLuint *);
    void (APIENTRY *DeleteBuffers)(GLsizei, const GLuint *);
} xf;

static BOOL xfer_ready(void)
{
    if (xf.state) return xf.state > 0;
    xf.state = -1;
#define XF(name, gl) if (!(xf.name = (void *)GetProcAddress(real, gl)) && \
                         !(xf.name = (void *)r_GetProcAddress(gl))) return FALSE
    XF(GenTextures, "glGenTextures");
    XF(TexParameteri, "glTexParameteri");
    XF(GenFramebuffers, "glGenFramebuffers");
    XF(BindFramebuffer, "glBindFramebuffer");
    XF(FramebufferTexture2D, "glFramebufferTexture2D");
    XF(CheckFramebufferStatus, "glCheckFramebufferStatus");
    XF(BlitFramebuffer, "glBlitFramebuffer");
    XF(GenBuffers, "glGenBuffers");
    XF(BindBuffer, "glBindBuffer");
    XF(BufferData, "glBufferData");
    XF(MapBufferRange, "glMapBufferRange");
    XF(UnmapBuffer, "glUnmapBuffer");
    XF(DeleteTextures, "glDeleteTextures");
    XF(DeleteFramebuffers, "glDeleteFramebuffers");
    XF(DeleteBuffers, "glDeleteBuffers");
#undef XF
    xf.state = 1;
    return TRUE;
}

static struct rc_state *cur_rc_state(void)
{
    struct gl_scale_state *st = cur_glstate();
    return st ? st->rcs : NULL;
}

/* Writes bitmap rectangle [x, x + rw) x [y, y + rh) into the current draw buffer through a texture that is kept
 * and reused. WineMetalGL's glDrawPixels hashes its image byte by byte (16 MB: 15 ms and more) and then keeps a
 * texture for each distinct image, up to 512 per context, which in Draft can grow to gigabytes.
 * The caller has reset the unpack state and disabled the scissor test; draw framebuffer 0 is bound. */
static BOOL seed_rect_by_texture(int w, int h, int x, int y, int rw, int rh, const BYTE *base, int stride)
{
    struct rc_state *rcs = tex_seed ? cur_rc_state() : NULL;
    const BYTE *pixels = base + (size_t)y * (size_t)stride + (size_t)x * 4;
    GLint old_tex = 0, old_read = 0;
    GLint row_len = (stride == rw * 4) ? 0 : (stride / 4);
    BOOL ok;

    if (!rcs || !xfer_ready()) return FALSE;
    r_glGetError();
    r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &old_read);
    if (!rcs->seed_tex) xf.GenTextures(1, &rcs->seed_tex);
    if (!rcs->seed_fbo) xf.GenFramebuffers(1, &rcs->seed_fbo);
    r_glBindTexture(GL_TEXTURE_2D, rcs->seed_tex);
    xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, rcs->seed_fbo);
    ok = rcs->seed_tex && rcs->seed_fbo;
    if (ok && (rcs->seed_w != w || rcs->seed_h != h))
    {
        r_glTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        xf.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        xf.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        xf.TexParameteri(GL_TEXTURE_2D, 0x813D /* GL_TEXTURE_MAX_LEVEL */, 0);
        xf.FramebufferTexture2D(GL_READ_FRAMEBUFFER_, 0x8CE0 /* GL_COLOR_ATTACHMENT0 */, GL_TEXTURE_2D,
                                rcs->seed_tex, 0);
        ok = xf.CheckFramebufferStatus(GL_READ_FRAMEBUFFER_) == 0x8CD5 /* GL_FRAMEBUFFER_COMPLETE */;
        rcs->seed_w = ok ? w : 0;
        rcs->seed_h = ok ? h : 0;
    }
    if (ok)
    {
        if (row_len) r_glPixelStorei(0x0CF2 /* GL_UNPACK_ROW_LENGTH */, row_len);
        r_glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, rw, rh, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
        if (row_len) r_glPixelStorei(0x0CF2, 0);
        xf.BlitFramebuffer(x, y, x + rw, y + rh, x, y, x + rw, y + rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        ok = r_glGetError() == GL_NO_ERROR;
    }
    xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, (GLuint)old_read);
    r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    if (!ok)
    {
        tex_seed = FALSE;
        fprintf(stderr, "memdc_gl: bitmap upload through a texture failed; using glDrawPixels\n");
        fflush(stderr);
    }
    return ok;
}

static void seed_rect(void (APIENTRY *win_pos)(GLint, GLint), int w, int h, int x, int y, int rw, int rh,
                      const BYTE *base, int stride)
{
    const BYTE *pixels = base + (size_t)y * (size_t)stride + (size_t)x * 4;
    GLint row_len = (stride == rw * 4) ? 0 : (stride / 4);
    if (rw <= 0 || rh <= 0) return;
    if (seed_rect_by_texture(w, h, x, y, rw, rh, base, stride)) return;
    if (row_len) r_glPixelStorei(0x0CF2 /* GL_UNPACK_ROW_LENGTH */, row_len);
    win_pos(x, y);
    r_glDrawPixels(rw, rh, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
    if (row_len) r_glPixelStorei(0x0CF2, 0);
}

/* Reads rectangle [x, x + rw) x [y, y + rh) of the read buffer into a 32-bit bitmap. Into a pixel buffer,
 * WineMetalGL swaps red and blue on the GPU; into plain memory it allocates and copies the image twice more and
 * swaps on the CPU. The caller has reset the pack state; no pack buffer is bound. */
static void read_rect(int x, int y, int rw, int rh, BYTE *dst, int stride)
{
    struct rc_state *rcs = pbo_read && is_wmgl ? cur_rc_state() : NULL;
    size_t row_bytes = (size_t)rw * 4, size = row_bytes * (size_t)rh;
    BYTE *rect_dst = dst + (size_t)y * (size_t)stride + (size_t)x * 4;
    const BYTE *src;
    BOOL ok = FALSE;
    int r;

    if (rw <= 0 || rh <= 0) return;
    if (rcs && size >= 262144 && xfer_ready())
    {
        r_glGetError();
        if (!rcs->read_pbo) xf.GenBuffers(1, &rcs->read_pbo);
        xf.BindBuffer(GL_PIXEL_PACK_BUFFER_, rcs->read_pbo);
        if (rcs->read_pbo_size < size)
        {
            xf.BufferData(GL_PIXEL_PACK_BUFFER_, (ptrdiff_t)size, NULL, 0x88E1 /* GL_STREAM_READ */);
            rcs->read_pbo_size = size;
        }
        r_glReadPixels(x, y, rw, rh, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        src = r_glGetError() == GL_NO_ERROR
                  ? xf.MapBufferRange(GL_PIXEL_PACK_BUFFER_, 0, (ptrdiff_t)size, 0x0001 /* GL_MAP_READ_BIT */)
                  : NULL;
        if (src)
        {
            if (x == 0 && (size_t)stride == row_bytes) memcpy(rect_dst, src, size);
            else for (r = 0; r < rh; r++) memcpy(rect_dst + (size_t)r * (size_t)stride, src + (size_t)r * row_bytes, row_bytes);
            ok = xf.UnmapBuffer(GL_PIXEL_PACK_BUFFER_);
        }
        xf.BindBuffer(GL_PIXEL_PACK_BUFFER_, 0);
        if (ok) return;
        r_glGetError();
        pbo_read = FALSE;
        fprintf(stderr, "memdc_gl: bitmap read through a pixel buffer failed; using glReadPixels directly\n");
        fflush(stderr);
    }
    if ((size_t)stride != row_bytes) r_glPixelStorei(GL_PACK_ROW_LENGTH_, stride / 4);
    r_glReadPixels(x, y, rw, rh, GL_BGRA, GL_UNSIGNED_BYTE, rect_dst);
    if ((size_t)stride != row_bytes) r_glPixelStorei(GL_PACK_ROW_LENGTH_, 0);
}

#define MAX_SEED_RECTS 16
struct tile_rect { int tx0, tx1, ty0, ty1; };

/* Seed a WineMetalGL memory-DC helper window from the memory DC's existing GDI bitmap pixels. */
static void seed_memdc(struct memdc *md)
{
    HGDIOBJ obj;
    DIBSECTION ds;
    int w, h, ntx, nty, n_rects = 0, i;
    struct tile_rect rects[MAX_SEED_RECTS];
    const BYTE *base;
    int stride;
    void (APIENTRY *win_pos)(GLint, GLint);
    GLboolean (APIENTRY *is_enabled)(GLenum);
    void (APIENTRY *color_mask)(GLboolean, GLboolean, GLboolean, GLboolean);
    void (APIENTRY *bind_fb)(GLenum, GLuint) = NULL;
    void (APIENTRY *bind_buf)(GLenum, GLuint) = NULL;
    GLint draw_buf = 0x0405, draw_fb = 0, unpack_buf = 0;
    GLint align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
    GLint cmask[4] = { 1, 1, 1, 1 };
    GLboolean en_scissor = 0, en_depth = 0, en_stencil = 0, en_blend = 0, en_logic = 0;
    BOOL partial_done = FALSE;
    int64_t uploaded_px = 0;
    LARGE_INTEGER t0, t1;

    if (!is_wmgl || !md || !md->wnd || !md->hdc) return;
    if (!r_glDrawBuffer || !r_glDrawPixels || !r_glEnable || !r_glDisable) return;
    obj = GetCurrentObject(md->hdc, OBJ_BITMAP);
    if (!obj) return;
    if (GetObjectW(obj, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits ||
        ds.dsBm.bmBitsPixel != 32 || ds.dsBmih.biHeight <= 0)
        return;

    bitmap_size(md->hdc, &w, &h);
    if (w > md->w) w = md->w;
    if (h > md->h) h = md->h;
    if (w <= 0 || h <= 0) return;

    if (perf) { InterlockedIncrement(&perf_seed_calls); QueryPerformanceCounter(&t0); }
    stride = ds.dsBm.bmWidthBytes;
    base = (const BYTE *)ds.dsBm.bmBits + (size_t)(ds.dsBm.bmHeight - h) * (size_t)stride;
    ntx = (w + MEMDC_TILE_W - 1) / MEMDC_TILE_W;
    nty = (h + MEMDC_TILE_H - 1) / MEMDC_TILE_H;

    if (lazy_memdc && md->seeded_once && md->hash_w == w && md->hash_h == h &&
        md->tile_hashes && md->tile_nx == ntx && md->tile_ny == nty)
    {
        int n_tiles = ntx * nty;
        BYTE dirty_stack[4096];
        uint64_t row_hashes_stack[256];
        BYTE *dirty_tiles = (n_tiles <= (int)sizeof(dirty_stack)) ? dirty_stack : malloc((size_t)n_tiles);
        uint64_t *row_hashes = (ntx <= 256) ? row_hashes_stack : malloc((size_t)ntx * sizeof(uint64_t));
        if (dirty_tiles && row_hashes)
        {
            int ty, tx, dirty_count = 0;
            int tx_min = ntx, tx_max = -1, ty_min = nty, ty_max = -1;
            int bbox_tiles;
            BOOL overflow = FALSE;

            memset(dirty_tiles, 0, (size_t)n_tiles);
            for (ty = 0; ty < nty; ty++)
            {
                int y0 = ty * MEMDC_TILE_H;
                int rows = (y0 + MEMDC_TILE_H <= h) ? MEMDC_TILE_H : (h - y0);
                uint64_t *prev = md->tile_hashes + (size_t)ty * (size_t)ntx;
                BYTE *drow = dirty_tiles + (size_t)ty * (size_t)ntx;
                memdc_hash_tile_band(base, stride, w, y0, rows, ntx, ty, row_hashes);
                for (tx = 0; tx < ntx; tx++)
                {
                    if (row_hashes[tx] != prev[tx])
                    {
                        prev[tx] = row_hashes[tx];
                        drow[tx] = 1;
                        dirty_count++;
                        if (tx < tx_min) tx_min = tx;
                        if (tx > tx_max) tx_max = tx;
                        if (ty < ty_min) ty_min = ty;
                        if (ty > ty_max) ty_max = ty;
                    }
                }
            }

            if (dirty_count == 0)
            {
                if (dirty_tiles != dirty_stack) free(dirty_tiles);
                if (row_hashes != row_hashes_stack) free(row_hashes);
                md->gl_dirty = FALSE;
                md->dirty_full = FALSE;
                SetRectEmpty(&md->dirty_rect);
                if (perf)
                {
                    QueryPerformanceCounter(&t1);
                    InterlockedIncrement(&perf_seed_skipped);
                    InterlockedExchangeAdd64(&perf_seed_qpc, t1.QuadPart - t0.QuadPart);
                }
                return;
            }

            bbox_tiles = (tx_max - tx_min + 1) * (ty_max - ty_min + 1);
            if (dirty_count * 10 >= bbox_tiles * 6)
            {
                rects[0].tx0 = tx_min; rects[0].tx1 = tx_max + 1;
                rects[0].ty0 = ty_min; rects[0].ty1 = ty_max + 1;
                n_rects = 1;
            }
            else
            {
                for (ty = ty_min; ty <= ty_max && !overflow; ty++)
                {
                    BYTE *drow = dirty_tiles + (size_t)ty * (size_t)ntx;
                    /* Bridge isolated 1-tile horizontal clean gaps to cut upload call count. */
                    for (tx = tx_min + 1; tx < tx_max; tx++)
                        if (!drow[tx] && drow[tx - 1] && drow[tx + 1]) drow[tx] = 1;
                    tx = tx_min;
                    while (tx <= tx_max)
                    {
                        int sx0, sx1, merged = 0;
                        while (tx <= tx_max && !drow[tx]) tx++;
                        if (tx > tx_max) break;
                        sx0 = tx;
                        while (tx <= tx_max && drow[tx]) tx++;
                        sx1 = tx;
                        for (i = 0; i < n_rects; i++)
                        {
                            if (rects[i].ty1 == ty && rects[i].tx0 == sx0 && rects[i].tx1 == sx1)
                            {
                                rects[i].ty1 = ty + 1;
                                merged = 1;
                                break;
                            }
                        }
                        if (!merged)
                        {
                            if (n_rects >= MAX_SEED_RECTS) { overflow = TRUE; break; }
                            rects[n_rects].tx0 = sx0;
                            rects[n_rects].tx1 = sx1;
                            rects[n_rects].ty0 = ty;
                            rects[n_rects].ty1 = ty + 1;
                            n_rects++;
                        }
                    }
                }
                if (overflow)
                {
                    rects[0].tx0 = tx_min; rects[0].tx1 = tx_max + 1;
                    rects[0].ty0 = ty_min; rects[0].ty1 = ty_max + 1;
                    n_rects = 1;
                }
            }
            partial_done = TRUE;
        }
        if (dirty_tiles && dirty_tiles != dirty_stack) free(dirty_tiles);
        if (row_hashes && row_hashes != row_hashes_stack) free(row_hashes);
    }

    win_pos = (void *)r_GetProcAddress("glWindowPos2i");
    if (!win_pos) return;
    is_enabled = (void *)r_GetProcAddress("glIsEnabled");
    color_mask = (void *)r_GetProcAddress("glColorMask");

    r_glGetIntegerv(GL_DRAW_BUFFER, &draw_buf);
    r_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &draw_fb);
    r_glGetIntegerv(0x88EF /* GL_PIXEL_UNPACK_BUFFER_BINDING */, &unpack_buf);
    r_glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    r_glGetIntegerv(0x0CF2 /* GL_UNPACK_ROW_LENGTH */, &row_len);
    r_glGetIntegerv(0x0CF3 /* GL_UNPACK_SKIP_ROWS */, &skip_rows);
    r_glGetIntegerv(0x0CF4 /* GL_UNPACK_SKIP_PIXELS */, &skip_px);
    r_glGetIntegerv(0x0C23 /* GL_COLOR_WRITEMASK */, cmask);
    if (is_enabled)
    {
        en_scissor = is_enabled(0x0C11 /* GL_SCISSOR_TEST */);
        en_depth   = is_enabled(0x0B71 /* GL_DEPTH_TEST */);
        en_stencil = is_enabled(0x0B90 /* GL_STENCIL_TEST */);
        en_blend   = is_enabled(0x0BE2 /* GL_BLEND */);
        en_logic   = is_enabled(0x0BF2 /* GL_COLOR_LOGIC_OP */);
    }
    r_glGetError();

    if (draw_fb && (bind_fb = (void *)r_GetProcAddress("glBindFramebuffer"))) bind_fb(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, 0);
    if (unpack_buf && (bind_buf = (void *)r_GetProcAddress("glBindBuffer"))) bind_buf(0x88EC /* GL_PIXEL_UNPACK_BUFFER */, 0);
    if (en_scissor) r_glDisable(0x0C11);
    if (en_depth)   r_glDisable(0x0B71);
    if (en_stencil) r_glDisable(0x0B90);
    if (en_blend)   r_glDisable(0x0BE2);
    if (en_logic)   r_glDisable(0x0BF2);
    if (color_mask) color_mask(1, 1, 1, 1);

    GdiFlush();
    r_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    r_glPixelStorei(0x0CF2, 0);
    r_glPixelStorei(0x0CF3, 0);
    r_glPixelStorei(0x0CF4, 0);
    r_glDrawBuffer(lazy_memdc ? draw_buf : 0x0408 /* GL_FRONT_AND_BACK */);

    if (partial_done)
    {
        for (i = 0; i < n_rects; i++)
        {
            int rx = rects[i].tx0 * MEMDC_TILE_W;
            int ry = rects[i].ty0 * MEMDC_TILE_H;
            int rw = rects[i].tx1 * MEMDC_TILE_W - rx;
            int rh = rects[i].ty1 * MEMDC_TILE_H - ry;
            if (rx + rw > w) rw = w - rx;
            if (ry + rh > h) rh = h - ry;
            seed_rect(win_pos, w, h, rx, ry, rw, rh, base, stride);
            uploaded_px += (int64_t)rw * (int64_t)rh;
        }
    }
    else
    {
        seed_rect(win_pos, w, h, 0, 0, w, h, base, stride);
        uploaded_px = (int64_t)w * (int64_t)h;
    }

    r_glDrawBuffer(draw_buf);
    r_glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    r_glPixelStorei(0x0CF2, row_len);
    r_glPixelStorei(0x0CF3, skip_rows);
    r_glPixelStorei(0x0CF4, skip_px);
    if (color_mask) color_mask(cmask[0] != 0, cmask[1] != 0, cmask[2] != 0, cmask[3] != 0);
    if (en_scissor) r_glEnable(0x0C11);
    if (en_depth)   r_glEnable(0x0B71);
    if (en_stencil) r_glEnable(0x0B90);
    if (en_blend)   r_glEnable(0x0BE2);
    if (en_logic)   r_glEnable(0x0BF2);
    if (bind_fb) bind_fb(0x8CA9, draw_fb);
    if (bind_buf) bind_buf(0x88EC, unpack_buf);
    r_glGetError();
    if (lazy_memdc && !partial_done)
        memdc_update_all_tile_hashes(md, base, stride, w, h);
    md->gl_dirty = FALSE;
    md->dirty_full = FALSE;
    SetRectEmpty(&md->dirty_rect);
    if (perf)
    {
        if (partial_done && uploaded_px < (int64_t)w * (int64_t)h)
            InterlockedIncrement(&perf_seed_partial);
        QueryPerformanceCounter(&t1);
        InterlockedExchangeAdd64(&perf_seed_qpc, t1.QuadPart - t0.QuadPart);
    }
}

/* Copy the rendered image of the current context into the memory DC's bitmap. */
static void copy_back(struct memdc *md, int caller)
{
    GLint draw_buf = GL_BACK, read_buf = GL_BACK, read_fb = 0, pack_buf = 0;
    GLint align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
    void (APIENTRY *bind_fb)(GLenum, GLuint) = NULL;
    void (APIENTRY *bind_buf)(GLenum, GLuint) = NULL;
    HGDIOBJ obj;
    DIBSECTION ds;
    int w, h;
    LARGE_INTEGER t0, t1;

    if (!md || !md->wnd) return;
    if (lazy_memdc && !md->gl_dirty && caller != CB_DELETE && caller != CB_SWAP) return;
    obj = GetCurrentObject(md->hdc, OBJ_BITMAP);
    if (!obj) return;
    if (perf) QueryPerformanceCounter(&t0);
    bitmap_size(md->hdc, &w, &h);
    if (w > md->w) w = md->w;
    if (h > md->h) h = md->h;

    r_glGetIntegerv(GL_DRAW_BUFFER, &draw_buf);
    r_glGetIntegerv(GL_READ_BUFFER, &read_buf);
    r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
    r_glGetIntegerv(GL_PACK_ROW_LENGTH_, &row_len);
    r_glGetIntegerv(GL_PACK_SKIP_ROWS_, &skip_rows);
    r_glGetIntegerv(GL_PACK_SKIP_PIXELS_, &skip_px);
    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &read_fb);
    r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
    r_glGetError(); /* discard errors from older contexts that lack these queries */
    if (read_fb && (bind_fb = (void *)r_GetProcAddress("glBindFramebuffer"))) bind_fb(GL_READ_FRAMEBUFFER_, 0);
    if (pack_buf && (bind_buf = (void *)r_GetProcAddress("glBindBuffer"))) bind_buf(GL_PIXEL_PACK_BUFFER_, 0);
    r_glReadBuffer(draw_buf);
    r_glPixelStorei(GL_PACK_ROW_LENGTH_, 0);
    r_glPixelStorei(GL_PACK_SKIP_ROWS_, 0);
    r_glPixelStorei(GL_PACK_SKIP_PIXELS_, 0);

    GdiFlush();
    if (GetObjectW(obj, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBits &&
        (ds.dsBm.bmBitsPixel == 32 || ds.dsBm.bmBitsPixel == 24) && ds.dsBmih.biHeight > 0)
    {
        static unsigned cb_dbg;
        BYTE *dst = (BYTE *)ds.dsBm.bmBits + (size_t)(ds.dsBm.bmHeight - h) * ds.dsBm.bmWidthBytes;
        uint32_t pre_px = 0, post_px = 0;
        GLenum err;
        if (debug) memcpy(&pre_px, dst, 4);
        /* Bottom-up DIB section like GL: read directly into it (rows aligned to 4 bytes). */
        r_glPixelStorei(GL_PACK_ALIGNMENT, 4);
        if (lazy_memdc && is_wmgl && ds.dsBm.bmBitsPixel == 32 &&
            !md->dirty_full && md->seeded_once && md->hash_w == w && md->hash_h == h &&
            !IsRectEmpty(&md->dirty_rect))
        {
            int x0 = md->dirty_rect.left < 0 ? 0 : md->dirty_rect.left;
            int y0 = md->dirty_rect.top < 0 ? 0 : md->dirty_rect.top;
            int x1 = md->dirty_rect.right > w ? w : md->dirty_rect.right;
            int y1 = md->dirty_rect.bottom > h ? h : md->dirty_rect.bottom;
            if (x1 > x0 && y1 > y0 && (int64_t)(x1 - x0) * (y1 - y0) * 10 < (int64_t)w * h * 7)
            {
                read_rect(x0, y0, x1 - x0, y1 - y0, dst, ds.dsBm.bmWidthBytes);
                memdc_update_tile_rect_hashes(md, dst, ds.dsBm.bmWidthBytes, w, h, x0, y0, x1, y1);
            }
            else
            {
                read_rect(0, 0, w, h, dst, ds.dsBm.bmWidthBytes);
                memdc_update_all_tile_hashes(md, dst, ds.dsBm.bmWidthBytes, w, h);
            }
        }
        else
        {
            if (ds.dsBm.bmBitsPixel == 32) read_rect(0, 0, w, h, dst, ds.dsBm.bmWidthBytes);
            else r_glReadPixels(0, 0, w, h, GL_BGR, GL_UNSIGNED_BYTE, dst);
            if (lazy_memdc && is_wmgl && ds.dsBm.bmBitsPixel == 32)
                memdc_update_all_tile_hashes(md, dst, ds.dsBm.bmWidthBytes, w, h);
        }
        if (debug && (cb_dbg++ % 20 == 0))
        {
            memcpy(&post_px, dst, 4);
            err = r_glGetError();
            TRACE("copy_back dib: %dx%d bpp=%d bh=%ld draw=%#x pre=%#08x post=%#08x err=%#x\n",
                  w, h, ds.dsBm.bmBitsPixel, (long)ds.dsBmih.biHeight, draw_buf, pre_px, post_px, err);
        }
    }
    else
    {
        /* Everything else (DDB, top-down, 16/8-bit): via a 32-bit buffer and SetDIBitsToDevice. */
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), w, h, 1, 32, BI_RGB } };
        BYTE *buf = malloc((size_t)w * h * 4);
        if (buf)
        {
            r_glPixelStorei(GL_PACK_ALIGNMENT, 4);
            r_glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, buf);
            SetDIBitsToDevice(md->hdc, 0, 0, w, h, 0, 0, 0, h, buf, &bmi, DIB_RGB_COLORS);
            free(buf);
        }
    }

    r_glPixelStorei(GL_PACK_ALIGNMENT, align);
    r_glPixelStorei(GL_PACK_ROW_LENGTH_, row_len);
    r_glPixelStorei(GL_PACK_SKIP_ROWS_, skip_rows);
    r_glPixelStorei(GL_PACK_SKIP_PIXELS_, skip_px);
    r_glReadBuffer(read_buf);
    if (bind_fb) bind_fb(GL_READ_FRAMEBUFFER_, read_fb);
    if (bind_buf) bind_buf(GL_PIXEL_PACK_BUFFER_, pack_buf);
    md->gl_dirty = FALSE;
    md->dirty_full = FALSE;
    SetRectEmpty(&md->dirty_rect);
    if (perf)
    {
        QueryPerformanceCounter(&t1);
        if (caller >= 0 && caller < CB_COUNT) InterlockedIncrement(&perf_cb_calls[caller]);
        InterlockedExchangeAdd64(&perf_cb_qpc, t1.QuadPart - t0.QuadPart);
    }
    TRACE("copied %dx%d to memory DC %p\n", w, h, md->hdc);
}

/* Format selection for memory DCs: only single-buffered RGBA window formats (which wglDescribePixelFormat
 * reports as bitmap-capable), scored by color/depth/stencil/alpha plus accum – so the choice
 * matches Solid Edge's own search. */
static int choose_memdc_format(HDC hdc, const PIXELFORMATDESCRIPTOR *want)
{
    PIXELFORMATDESCRIPTOR p;
    unsigned best_delta = ~0u;
    int i, n, best = 0;

    n = r_DescribePixelFormat(hdc, 1, sizeof(p), &p);
    for (i = 1; i <= n; i++)
    {
        unsigned d = 0;
        if (!r_DescribePixelFormat(hdc, i, sizeof(p), &p)) continue;
        if (!(p.dwFlags & PFD_DRAW_TO_WINDOW) || !(p.dwFlags & PFD_SUPPORT_OPENGL) ||
            (p.dwFlags & PFD_DOUBLEBUFFER) || p.iPixelType != PFD_TYPE_RGBA)
            continue;
#define BEWERTE(feld, fehlt, zuwenig) \
        if (want->feld && !p.feld) d += fehlt; \
        else if (want->feld > p.feld) d += zuwenig; \
        else if (want->feld < p.feld) d += 1;
        BEWERTE(cColorBits, 10000, 100)
        BEWERTE(cDepthBits, 10000, 200)
        BEWERTE(cStencilBits, 10000, 400)
        BEWERTE(cAlphaBits, 10000, 100)
        BEWERTE(cAccumBits, 1000, 10)
#undef BEWERTE
        if (d < best_delta) { best_delta = d; best = i; }
    }
    return best;
}

/* Call before copying depth into the window's framebuffer. WineMetalGL drops the window's depth at every present: the
 * first draw after it does not load the old depth. It forgets to cancel that when depth is copied in before that draw,
 * so the copy is lost too. Solid Edge does just this for a selection (restore color and depth of the model, draw the
 * highlight on top), and the highlight then showed the hidden faces and edges.
 * A clear with the depth mask off changes no pixel but counts as that first draw. */
static void wmgl_keep_copied_depth(void)
{
    struct gl_scale_state *st = cur_glstate();
    GLint depth_mask = GL_TRUE;
    if (!depth_copy_fix || !is_wmgl || (st && st->list_mode)) return;
    r_glGetIntegerv(GL_DEPTH_WRITEMASK, &depth_mask);
    if (depth_mask) r_glDepthMask(GL_FALSE);
    r_glClear(GL_DEPTH_BUFFER_BIT);
    if (depth_mask) r_glDepthMask(GL_TRUE);
}

static void window_depth_copied(struct gl_scale_state *st, const void *region, BOOL save, unsigned bits, int x, int y, int w, int h);

#include "bufregion.c"

/* ---- MEMDC_GL_KEEP_DEPTH: the window's depth and stencil outlive a present, as with the drivers on Windows ----
 * WineMetalGL drops both at each SwapBuffers and each flush of the front buffer. OpenGL allows that, but Solid Edge draws a
 * selection on top of the picture that is already shown, with the depth test on and depth writes off. Without the
 * model's depth, faces and edges further back cover the ones in front until the view moves and everything is redrawn.
 * So depth and stencil are copied to a framebuffer object before a present, and put back when something first needs them.
 * A frame that starts with a full glClear does not need them; it costs one copy on the GPU. */
static void window_depth_log(const char *what, const char *detail)
{
    static int lines;
    if (keep_depth > 1 && lines++ < 20000)
        fprintf(stderr, "memdc_gl depth: [%lu] %s%s, draw buffer %#x\n", GetTickCount(), what, detail, current_draw_buffer);
}

static void window_depth_save(HDC dc)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;
    HWND wnd;
    int w, h;

    if (!keep_depth || !depth_copy_fix || !is_wmgl || !rcs || rcs->kept_failed || st->list_mode || current_md() ||
        !r_GetCurrentDC || r_GetCurrentDC() != dc || !(wnd = WindowFromDC(dc)) || !br_ready())
        return;
    draw_area_size(&w, &h);
    if (w <= 0 || h <= 0) return;
    /* Nothing has touched the window's depth since the last present: the copy still holds it. */
    if (rcs->kept_waiting && rcs->kept_wnd == wnd && rcs->kept_w == w && rcs->kept_h == h) return;
    rcs->kept_waiting = FALSE;
    if (!rcs->kept_checked)
    {
        GLint depth = 0;
        int i;
        if (st->draw_fbo || st->read_fbo) return;   /* ask about the window itself, next time */
        rcs->kept_checked = TRUE;
        r_glGetIntegerv(0x0D56 /* GL_DEPTH_BITS */, &depth);
        if (!depth || !(rcs->kept_depth = calloc(1, sizeof(*rcs->kept_depth)))) { rcs->kept_failed = TRUE; return; }
        rcs->kept_depth->bits = WGL_DEPTH_BUFFER_BIT_ARB | WGL_STENCIL_BUFFER_BIT_ARB;
        for (i = 0; i < 16 && r_glGetError(); i++) {}
        region_blit(rcs->kept_depth, TRUE, 0, 0, w, h, 0, 0);
        if (r_glGetError()) { rcs->kept_failed = TRUE; window_depth_log("cannot be copied", ""); return; }
    }
    else if (!region_blit(rcs->kept_depth, TRUE, 0, 0, w, h, 0, 0)) return;
    rcs->kept_wnd = wnd;
    rcs->kept_w = w;
    rcs->kept_h = h;
    rcs->kept_waiting = TRUE;
    window_depth_log("present", "");
}

static void window_depth_put_back(struct gl_scale_state *st, const char *why)
{
    struct rc_state *rcs = st->rcs;
    HDC dc = r_GetCurrentDC();
    int w, h;
    rcs->kept_waiting = FALSE;   /* first: region_blit gets here again */
    draw_area_size(&w, &h);
    if (!dc || WindowFromDC(dc) != rcs->kept_wnd || w != rcs->kept_w || h != rcs->kept_h) return;
    region_blit(rcs->kept_depth, FALSE, 0, 0, w, h, 0, 0);
    window_depth_log("put back for ", why);
}

/* Before glClear: a clear of the whole depth buffer makes the copy useless. */
static void window_depth_clear(GLbitfield mask)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;
    GLboolean scissor, depth_mask;
    if (!rcs || !rcs->kept_waiting || st->draw_fbo || st->list_mode) return;
    if (mask & GL_DEPTH_BUFFER_BIT)
    {
        if (rcs->state_valid) { scissor = rcs->scissor_en; depth_mask = rcs->depth_mask; }
        else { scissor = p_IsEnabled(GL_SCISSOR_TEST); p_GetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask); }
        if (scissor && depth_mask)
        {
            GLint box[4] = { 0 };
            r_glGetIntegerv(GL_SCISSOR_BOX, box);
            scissor = box[0] > 0 || box[1] > 0 || box[0] + box[2] < rcs->kept_w || box[1] + box[3] < rcs->kept_h;
        }
        if (!scissor && depth_mask) { rcs->kept_waiting = FALSE; return; }
    }
    window_depth_use(st, "a partial clear");
}

/* Before a buffer region is copied from or to the window. */
static void window_depth_copied(struct gl_scale_state *st, const void *region, BOOL save, unsigned bits, int x, int y, int w, int h)
{
    struct rc_state *rcs = st ? st->rcs : NULL;
    if (!rcs || region == rcs->kept_depth || !(bits & (WGL_DEPTH_BUFFER_BIT_ARB | WGL_STENCIL_BUFFER_BIT_ARB))) return;
    window_depth_log(save ? "region saved" : "region restored", "");
    if (!save && (bits & WGL_DEPTH_BUFFER_BIT_ARB) && x <= 0 && y <= 0 && x + w >= rcs->kept_w && y + h >= rcs->kept_h)
        rcs->kept_waiting = FALSE;   /* all of it is replaced */
    window_depth_use(st, save ? "saving a region" : "restoring a region");
}

static void window_depth_free(struct rc_state *rcs)   /* its context is current */
{
    if (rcs->kept_depth->fbo) p_DeleteFramebuffers(1, &rcs->kept_depth->fbo);
    if (rcs->kept_depth->depth) p_DeleteRenderbuffers(1, &rcs->kept_depth->depth);
    free(rcs->kept_depth);
    rcs->kept_depth = NULL;
    rcs->kept_waiting = rcs->kept_checked = FALSE;
}
#include "font_outlines.c"

/* ---- Diagnostics: paths of Solid Edge "regions" (method 3 = glBlitFramebuffer) and draw buffers ---- */
static void (APIENTRY *r_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (APIENTRY *r_glDrawBuffer)(GLenum);
static void (APIENTRY *r_glCopyPixels)(GLint, GLint, GLsizei, GLsizei, GLenum);
static void (APIENTRY *r_glDrawPixels)(GLsizei, GLsizei, GLenum, GLenum, const void *);

/* Front-buffer drawing: Solid Edge draws overlays (hover highlights) directly into GL_FRONT and does not
 * call SwapBuffers. Some backends only flush the front buffer in glFlush/glFinish. With MEMDC_GL_FRONT_FLUSH=1
 * the wrapper triggers this path itself as soon as FRONT is drawn/copied into or when leaving FRONT. */
static GLenum current_draw_buffer = 0x0405;   /* last set via glDrawBuffer (assuming GL_BACK) */
static BOOL front_dirty;
static int front_flush;

static BOOL front_flush_enabled(void)
{
    return front_flush;
}

static BOOL drawing_to_front(void)
{
    return current_draw_buffer == 0x0404 || current_draw_buffer == 0x0408;
}

static BOOL compiling_list(void)
{
    struct gl_scale_state *st = tls_glstate != TLS_OUT_OF_INDEXES ? TlsGetValue(tls_glstate) : NULL;
    return st && st->list_mode == GL_COMPILE;
}

/* A draw into GL_FRONT that needs a present: into a window, and executed rather than recorded in a list. */
static void mark_front_dirty(void)
{
    if (!current_md() && !compiling_list()) front_dirty = TRUE;
}

/* After drawing/copying into FRONT: flush front buffer via backend (optional) or mark as "dirty". */
/* Diagnostic time series: once per second (only if something happened) a line with all GL counters. */
enum { C_FLUSH, C_FINISH, C_SWAP, C_BLIT, C_BLIT_DEFAULT, C_DRAWBUF_FRONT, C_DRAWBUF_BACK, C_LOGICOP, C_LOGIC_ON,
       C_COPYPIX, C_DRAWPIX, C_BEGIN_LINES, C_BEGIN_FACES, C_BEGIN_POINTS, C_FRONT_OPS, C_HUD_CUBE,
       C_HUD_CUBE_FRONT, C_COUNT };
static const char *const counter_name[C_COUNT] = {
    "flush", "finish", "swap", "blit", "blit->default-FB", "drawbuf FRONT", "drawbuf BACK", "logicop", "logicop on",
    "copypixels", "drawpixels", "glBegin lines", "glBegin faces", "glBegin points", "ops in FRONT",
    "glBegin from HUDCamera", "of which in FRONT" };
static unsigned counters[C_COUNT];

static void log_summary(void)
{
    static DWORD last_tick;
    DWORD now;
    char line[512];
    int i, n = 0, any_nonzero = 0;
    if (!debug) return;
    now = GetTickCount();
    if (now - last_tick < 1000) return;
    last_tick = now;
    for (i = 0; i < C_COUNT; i++)
    {
        if (!counters[i]) continue;
        any_nonzero = 1;
        n += snprintf(line + n, sizeof(line) - n, " %s=%u", counter_name[i], counters[i]);
        if (n >= (int)sizeof(line) - 1) break;
        counters[i] = 0;
    }
    if (any_nonzero) TRACE("Activity/s:%s\n", line);
}

static void after_front_op(const char *was)
{
    static unsigned n;
    if (!drawing_to_front()) return;
    counters[C_FRONT_OPS]++;
    mark_front_dirty();
    if (debug && (++n <= 30 || n % 200 == 0)) TRACE("%s in FRONT #%u\n", was, n);
    if (front_flush_enabled()) { r_glFlush(); front_dirty = FALSE; }
}

static void log_caller(const char *was, void *ret);

static void APIENTRY my_BlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0,
                                         GLint dx1, GLint dy1, GLbitfield mask, GLenum filter)
{
    static unsigned n;
    if (debug)
    {
        counters[C_BLIT]++;
        log_caller("glBlitFramebuffer", __builtin_return_address(0));
        log_summary();
        if (++n <= 40 || n % 200 == 0)
        {
            GLint rfb = -1, dfb = -1, rb = 0, db = 0;
            r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &rfb);
            r_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &dfb);
            r_glGetIntegerv(GL_READ_BUFFER, &rb);
            r_glGetIntegerv(GL_DRAW_BUFFER, &db);
            TRACE("glBlitFramebuffer #%u: (%d,%d)-(%d,%d) -> (%d,%d)-(%d,%d) mask %#x, read-FB %d/%#x -> draw-FB %d/%#x\n",
                  n, sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, rfb, rb, dfb, db);
        }
    }
    if (is_scaled_ctx())
    {
        struct gl_scale_state *st = cur_glstate();
        GLuint rfb = st ? st->read_fbo : 0, dfb = st ? st->draw_fbo : 0;
        int orig_sw = sx1 - sx0, orig_sh = sy1 - sy0;
        int orig_dw = dx1 - dx0, orig_dh = dy1 - dy0;
        BOOL rs = fbo_is_scaled(rfb), ds = fbo_is_scaled(dfb);
        if (rs) { sx0 >>= 1; sy0 >>= 1; sx1 = (sx1 + 1) >> 1; sy1 = (sy1 + 1) >> 1; }
        if (ds) { dx0 >>= 1; dy0 >>= 1; dx1 = (dx1 + 1) >> 1; dy1 = (dy1 + 1) >> 1; }
        if (rs && ds)
        {
            if (orig_sw == orig_dw) dx1 = dx0 + (sx1 - sx0);
            if (orig_sh == orig_dh) dy1 = dy0 + (sy1 - sy0);
        }
    }
    if (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT))
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && (!st->draw_fbo || !st->read_fbo))
        {
            window_depth_log(st->draw_fbo ? "copied out of the window" : "copied into the window", "");
            window_depth_use(st, "a copy");
        }
    }
    if (mask & GL_DEPTH_BUFFER_BIT)
    {
        GLint dfb = 0;
        r_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &dfb);
        if (!dfb) wmgl_keep_copied_depth();
    }
    if (perf)
    {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        r_BlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
        QueryPerformanceCounter(&t1);
        InterlockedIncrement(&perf_blit_calls);
        InterlockedExchangeAdd64(&perf_blit_qpc, t1.QuadPart - t0.QuadPart);
    }
    else
        r_BlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
    depth_mark_dirty(TRUE, mask);
    if (debug || is_wmgl || current_md() || readpix_cache)
    {
        GLint dfb = 0, rfb = 0;
        r_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &dfb);
        if (readpix_cache && !current_md())
        {
            struct gl_scale_state *st = cur_glstate();
            HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
            if (dfb)
            {
                rpix_invalidate_fbo(cur_rc, (GLuint)dfb);
            }
            else if (st)
            {
                GLint db = (GLint)current_draw_buffer;
                r_glGetIntegerv(GL_DRAW_BUFFER, &db);
                if (db != 0x0404 /* GL_FRONT */)
                {
                    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &rfb);
                    st->default_fb_gen = rpix_next_gen();
                    if (rfb && (mask & GL_COLOR_BUFFER_BIT) &&
                        sx0 == 0 && sy0 == 0 && dx0 == 0 && dy0 == 0 &&
                        sx1 == dx1 && sy1 == dy1 && sx1 > 0 && sy1 > 0)
                    {
                        st->back_lineage_fbo = (GLuint)rfb;
                        st->back_lineage_gen = rpix_get_or_init_fbo_gen(cur_rc, (GLuint)rfb);
                        st->back_lineage_w = dx1;
                        st->back_lineage_h = dy1;
                    }
                    else
                    {
                        st->back_lineage_gen = 0;
                    }
                }
            }
        }
        if (!dfb)
        {
            struct memdc *md = current_md();
            if (md) memdc_mark_dirty(md);
            counters[C_BLIT_DEFAULT]++;
            after_front_op("glBlitFramebuffer");
        }
    }
}

/* ---- Non-Retina 3D viewport GL wrappers ---- */
static void apply_scaled_rect(GLint x, GLint y, GLsizei w, GLsizei h, int min_wh,
                              GLint *ox, GLint *oy, GLsizei *ow, GLsizei *oh)
{
    int nx = x >> 1, ny = y >> 1;
    int nw = ((x + w + 1) >> 1) - nx, nh = ((y + h + 1) >> 1) - ny;
    if (nw < min_wh) nw = min_wh;
    if (nh < min_wh) nh = min_wh;
    *ox = nx; *oy = ny; *ow = nw; *oh = nh;
}

void APIENTRY glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    struct gl_scale_state *st;
    if (is_scaled_ctx() && (st = cur_glstate()))
    {
        st->app_vp[0] = x; st->app_vp[1] = y; st->app_vp[2] = w; st->app_vp[3] = h;
        st->has_vp = TRUE;
        if (fbo_is_scaled(st->draw_fbo))
        {
            GLint sx, sy; GLsizei sw, sh;
            apply_scaled_rect(x, y, w, h, 1, &sx, &sy, &sw, &sh);
            r_glViewport(sx, sy, sw, sh);
            return;
        }
    }
    r_glViewport(x, y, w, h);
}

void APIENTRY glScissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    struct gl_scale_state *st;
    struct memdc *md = current_md();
    if (md)
    {
        md->scissor_rect.left = x;
        md->scissor_rect.top = y;
        md->scissor_rect.right = x + w;
        md->scissor_rect.bottom = y + h;
    }
    if (is_scaled_ctx() && (st = cur_glstate()))
    {
        st->app_sc[0] = x; st->app_sc[1] = y; st->app_sc[2] = w; st->app_sc[3] = h;
        st->has_sc = TRUE;
        if (fbo_is_scaled(st->draw_fbo))
        {
            GLint sx, sy; GLsizei sw, sh;
            apply_scaled_rect(x, y, w, h, 0, &sx, &sy, &sw, &sh);
            r_glScissor(sx, sy, sw, sh);
            return;
        }
    }
    r_glScissor(x, y, w, h);
}

/* Visual.dll asks for GL_ARRAY_BUFFER_BINDING before every draw, about a thousand times in a frame of a larger part.
 * WineMetalGL collects calls that return nothing and hands them over many at a time, but a question has to leave Windows
 * code at once and takes the collected calls with it. The answer is known here: only glBindBuffer sets this binding.
 * What else can change it (a deleted buffer, glPopClientAttrib) makes the next question go to the driver again.
 * MEMDC_GL_QUERY_CACHE=0 always asks. */
#define GL_ARRAY_BUFFER_          0x8892
#define GL_ARRAY_BUFFER_BINDING_  0x8894
static BOOL query_cache = TRUE;
static void (APIENTRY *r_BindBuffer)(GLenum, GLuint);
static void (APIENTRY *r_DeleteBuffers)(GLsizei, const GLuint *);
static void (APIENTRY *r_PushClientAttribDefault)(GLbitfield);
static void (APIENTRY *r_glPopClientAttrib)(void);

static BOOL tracked_array_buffer(GLint *value)
{
    struct rc_state *rcs = query_cache ? cur_rc_state() : NULL;
    if (!rcs || !rcs->array_buffer_known) return FALSE;
    *value = (GLint)rcs->array_buffer;
    return TRUE;
}

static void forget_array_buffer(void)
{
    struct rc_state *rcs = cur_rc_state();
    if (rcs) rcs->array_buffer_known = FALSE;
}

static void APIENTRY my_BindBuffer(GLenum target, GLuint buffer)
{
    struct rc_state *rcs;
    r_BindBuffer(target, buffer);
    if (target != GL_ARRAY_BUFFER_ || !(rcs = cur_rc_state())) return;
    rcs->array_buffer = buffer;
    rcs->array_buffer_known = TRUE;
}

static void APIENTRY my_DeleteBuffers(GLsizei n, const GLuint *buffers)
{
    r_DeleteBuffers(n, buffers);
    forget_array_buffer();
}

static void APIENTRY my_PushClientAttribDefault(GLbitfield mask)
{
    r_PushClientAttribDefault(mask);
    forget_array_buffer();
}

void APIENTRY glPopClientAttrib(void)
{
    r_glPopClientAttrib();
    forget_array_buffer();
}

static PROC buffer_proc(LPCSTR name, PROC p)
{
    if (!p || !query_cache) return NULL;
    if (!strcmp(name, "glBindBuffer") || !strcmp(name, "glBindBufferARB"))
    {
        if (!r_BindBuffer) r_BindBuffer = (void *)p;
        return (PROC)my_BindBuffer;
    }
    if (!strcmp(name, "glDeleteBuffers") || !strcmp(name, "glDeleteBuffersARB"))
    {
        if (!r_DeleteBuffers) r_DeleteBuffers = (void *)p;
        return (PROC)my_DeleteBuffers;
    }
    if (!strcmp(name, "glPushClientAttribDefaultEXT"))
    {
        r_PushClientAttribDefault = (void *)p;
        return (PROC)my_PushClientAttribDefault;
    }
    if (!strcmp(name, "glPopClientAttrib")) return (PROC)glPopClientAttrib;
    return NULL;
}

void APIENTRY glGetIntegerv(GLenum pname, GLint *params)
{
    if (ui_trace.on) ui_trace_gl("glGetIntegerv", __builtin_return_address(0));
    if (pname == GL_ARRAY_BUFFER_BINDING_ && params && tracked_array_buffer(params))
    {
        if (ui_trace.on && ui_trace_here()) ui_trace.gl_known++;
        return;
    }
    r_glGetIntegerv(pname, params);
    if (params && is_scaled_ctx())
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && fbo_is_scaled(st->draw_fbo))
        {
            if (pname == 0x0BA2 /* GL_VIEWPORT */ && st->has_vp)
                memcpy(params, st->app_vp, sizeof(st->app_vp));
            else if (pname == 0x0C10 /* GL_SCISSOR_BOX */ && st->has_sc)
                memcpy(params, st->app_sc, sizeof(st->app_sc));
        }
    }
}

void APIENTRY glGetFloatv(GLenum pname, GLfloat *params)
{
    r_glGetFloatv(pname, params);
    if (params && is_scaled_ctx())
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && fbo_is_scaled(st->draw_fbo))
        {
            int i;
            if (pname == 0x0BA2 && st->has_vp)
                for (i = 0; i < 4; i++) params[i] = (GLfloat)st->app_vp[i];
            else if (pname == 0x0C10 && st->has_sc)
                for (i = 0; i < 4; i++) params[i] = (GLfloat)st->app_sc[i];
        }
    }
}

static void rect_tex_record(struct rc_state *rcs, GLuint tex, GLenum ifmt, GLsizei w, GLsizei h)
{
    int i, free_i = -1;
    if (!rcs || !tex) return;
    if (ifmt == 0x1903 /* GL_RED */) ifmt = 0x8229 /* GL_R8 */;
    else if (ifmt == 0x1908 /* GL_RGBA */) ifmt = 0x8058 /* GL_RGBA8 */;
    for (i = 0; i < RC_MAX_RECT_TEX; i++)
    {
        if (rcs->rect_tex[i].tex == tex)
        {
            rcs->rect_tex[i].ifmt = ifmt;
            rcs->rect_tex[i].w = w;
            rcs->rect_tex[i].h = h;
            return;
        }
        if (!rcs->rect_tex[i].tex && free_i < 0) free_i = i;
    }
    i = (free_i >= 0) ? free_i : 0;
    rcs->rect_tex[i].tex = tex;
    rcs->rect_tex[i].ifmt = ifmt;
    rcs->rect_tex[i].w = w;
    rcs->rect_tex[i].h = h;
}

static BOOL rect_tex_matches(struct rc_state *rcs, GLuint tex, GLenum ifmt, GLsizei w, GLsizei h)
{
    int i;
    if (!rcs || !tex) return FALSE;
    if (ifmt == 0x1903 /* GL_RED */) ifmt = 0x8229 /* GL_R8 */;
    else if (ifmt == 0x1908 /* GL_RGBA */) ifmt = 0x8058 /* GL_RGBA8 */;
    for (i = 0; i < RC_MAX_RECT_TEX; i++)
    {
        if (rcs->rect_tex[i].tex == tex)
            return rcs->rect_tex[i].ifmt == ifmt && rcs->rect_tex[i].w == w && rcs->rect_tex[i].h == h;
    }
    return FALSE;
}

static void rect_tex_forget(struct rc_state *rcs, GLuint tex)
{
    int i;
    if (!rcs || !tex) return;
    for (i = 0; i < RC_MAX_RECT_TEX; i++)
    {
        if (rcs->rect_tex[i].tex == tex)
            rcs->rect_tex[i].tex = 0;
    }
    if (rcs->hilite_dst_tex == tex) rcs->hilite_dst_tex = 0;
}

static struct
{
    int state;   /* 0 = unchecked, 1 = ok, -1 = missing */
    void (APIENTRY *GenTextures)(GLsizei, GLuint *);
    void (APIENTRY *DeleteTextures)(GLsizei, const GLuint *);
    void (APIENTRY *TexParameteri)(GLenum, GLenum, GLint);
    void (APIENTRY *GenFramebuffers)(GLsizei, GLuint *);
    void (APIENTRY *DeleteFramebuffers)(GLsizei, const GLuint *);
    void (APIENTRY *BindFramebuffer)(GLenum, GLuint);
    void (APIENTRY *FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (APIENTRY *CheckFramebufferStatus)(GLenum);
    void (APIENTRY *BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    GLuint (APIENTRY *CreateShader)(GLenum);
    void (APIENTRY *ShaderSource)(GLuint, GLsizei, const char *const *, const GLint *);
    void (APIENTRY *CompileShader)(GLuint);
    void (APIENTRY *GetShaderiv)(GLuint, GLenum, GLint *);
    void (APIENTRY *DeleteShader)(GLuint);
    GLuint (APIENTRY *CreateProgram)(void);
    void (APIENTRY *AttachShader)(GLuint, GLuint);
    void (APIENTRY *LinkProgram)(GLuint);
    void (APIENTRY *GetProgramiv)(GLuint, GLenum, GLint *);
    void (APIENTRY *DeleteProgram)(GLuint);
    void (APIENTRY *UseProgram)(GLuint);
    GLint (APIENTRY *GetUniformLocation)(GLuint, const char *);
    void (APIENTRY *Uniform1i)(GLint, GLint);
    void (APIENTRY *Uniform1f)(GLint, GLfloat);
    void (APIENTRY *Uniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
    void (APIENTRY *ActiveTexture)(GLenum);
    void (APIENTRY *GenVertexArrays)(GLsizei, GLuint *);
    void (APIENTRY *BindVertexArray)(GLuint);
    void (APIENTRY *DeleteVertexArrays)(GLsizei, const GLuint *);
    void (APIENTRY *GetBooleanv)(GLenum, GLboolean *);
    GLboolean (APIENTRY *IsEnabled)(GLenum);
    void (APIENTRY *StencilMaskSeparate)(GLenum, GLuint);
} hgl;

static BOOL hilite_gl_ready(void)
{
    if (hgl.state) return hgl.state > 0;
    hgl.state = -1;
#define HG(name, gl) if (!(hgl.name = (void *)GetProcAddress(real, gl)) && \
                         !(hgl.name = (void *)r_GetProcAddress(gl))) return FALSE
    HG(GenTextures, "glGenTextures");
    HG(DeleteTextures, "glDeleteTextures");
    HG(TexParameteri, "glTexParameteri");
    HG(GenFramebuffers, "glGenFramebuffers");
    HG(DeleteFramebuffers, "glDeleteFramebuffers");
    HG(BindFramebuffer, "glBindFramebuffer");
    HG(FramebufferTexture2D, "glFramebufferTexture2D");
    HG(CheckFramebufferStatus, "glCheckFramebufferStatus");
    HG(BlitFramebuffer, "glBlitFramebuffer");
    HG(CreateShader, "glCreateShader");
    HG(ShaderSource, "glShaderSource");
    HG(CompileShader, "glCompileShader");
    HG(GetShaderiv, "glGetShaderiv");
    HG(DeleteShader, "glDeleteShader");
    HG(CreateProgram, "glCreateProgram");
    HG(AttachShader, "glAttachShader");
    HG(LinkProgram, "glLinkProgram");
    HG(GetProgramiv, "glGetProgramiv");
    HG(DeleteProgram, "glDeleteProgram");
    HG(UseProgram, "glUseProgram");
    HG(GetUniformLocation, "glGetUniformLocation");
    HG(Uniform1i, "glUniform1i");
    HG(ActiveTexture, "glActiveTexture");
    HG(GenVertexArrays, "glGenVertexArrays");
    HG(BindVertexArray, "glBindVertexArray");
    HG(DeleteVertexArrays, "glDeleteVertexArrays");
    HG(GetBooleanv, "glGetBooleanv");
    HG(IsEnabled, "glIsEnabled");
    hgl.StencilMaskSeparate = (void *)GetProcAddress(real, "glStencilMaskSeparate");
    if (!hgl.StencilMaskSeparate) hgl.StencilMaskSeparate = (void *)r_GetProcAddress("glStencilMaskSeparate");
    hgl.Uniform1f = (void *)GetProcAddress(real, "glUniform1f");
    if (!hgl.Uniform1f) hgl.Uniform1f = (void *)r_GetProcAddress("glUniform1f");
    hgl.Uniform4f = (void *)GetProcAddress(real, "glUniform4f");
    if (!hgl.Uniform4f) hgl.Uniform4f = (void *)r_GetProcAddress("glUniform4f");
#undef HG
    hgl.state = 1;
    return TRUE;
}

static GLuint hilite_compile_prog(const char *vs_src, const char *fs_src)
{
    GLuint vs = 0, fs = 0, prog = 0;
    GLint ok = 0;
    vs = hgl.CreateShader(0x8B31 /* GL_VERTEX_SHADER */);
    fs = hgl.CreateShader(0x8B30 /* GL_FRAGMENT_SHADER */);
    if (!vs || !fs) goto fail;
    hgl.ShaderSource(vs, 1, &vs_src, NULL);
    hgl.CompileShader(vs);
    hgl.GetShaderiv(vs, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!ok) goto fail;
    hgl.ShaderSource(fs, 1, &fs_src, NULL);
    hgl.CompileShader(fs);
    hgl.GetShaderiv(fs, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!ok) goto fail;
    prog = hgl.CreateProgram();
    if (!prog) goto fail;
    hgl.AttachShader(prog, vs);
    hgl.AttachShader(prog, fs);
    hgl.LinkProgram(prog);
    hgl.GetProgramiv(prog, 0x8B82 /* GL_LINK_STATUS */, &ok);
    if (!ok) goto fail;
    hgl.DeleteShader(vs);
    hgl.DeleteShader(fs);
    return prog;
fail:
    if (vs) hgl.DeleteShader(vs);
    if (fs) hgl.DeleteShader(fs);
    if (prog) hgl.DeleteProgram(prog);
    return 0;
}

static BOOL is_hilite_caller(void *ret)
{
    if (fast_hilite >= 2) return TRUE;
    if (fast_hilite <= 0) return FALSE;
    if (!visual_mod_base)
    {
        HMODULE vm = GetModuleHandleW(L"Visual.dll");
        if (vm)
        {
            IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)vm;
            if (dos->e_magic == IMAGE_DOS_SIGNATURE)
            {
                IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)vm + dos->e_lfanew);
                if (nt->Signature == IMAGE_NT_SIGNATURE)
                {
                    visual_mod_base = (BYTE *)vm;
                    visual_mod_end = (BYTE *)vm + nt->OptionalHeader.SizeOfImage;
                }
            }
        }
    }
    return visual_mod_base && (BYTE *)ret >= visual_mod_base && (BYTE *)ret < visual_mod_end;
}

static void hilite_setup_stencil_tex_params(void)
{
    hgl.TexParameteri(GL_TEXTURE_2D, 0x2801 /* MIN */, 0x2600 /* NEAREST */);
    hgl.TexParameteri(GL_TEXTURE_2D, 0x2800 /* MAG */, 0x2600 /* NEAREST */);
    hgl.TexParameteri(GL_TEXTURE_2D, 0x2802 /* WRAP_S */, 0x812F /* CLAMP_TO_EDGE */);
    hgl.TexParameteri(GL_TEXTURE_2D, 0x2803 /* WRAP_T */, 0x812F /* CLAMP_TO_EDGE */);
    hgl.TexParameteri(GL_TEXTURE_2D, 0x813C /* BASE_LEVEL */, 0);
    hgl.TexParameteri(GL_TEXTURE_2D, 0x813D /* MAX_LEVEL */, 0);
}

static BOOL hilite_ensure_ready(struct rc_state *rcs, GLsizei w, GLsizei h)
{
    static const struct { GLenum ifmt, fmt, type, attach; BOOL set_mode; } cands[] = {
        { 0x88F0 /* DEPTH24_STENCIL8 */, 0x84F9 /* DEPTH_STENCIL */, 0x84FA /* UNSIGNED_INT_24_8 */, 0x821A /* DEPTH_STENCIL_ATT */, TRUE },
        { 0x8CAD /* DEPTH32F_STENCIL8 */, 0x84F9, 0x8DAD /* FLOAT_32_UNSIGNED_INT_24_8_REV */, 0x821A, TRUE },
        { 0x8D48 /* STENCIL_INDEX8 */, 0x1901 /* STENCIL_INDEX */, 0x1401 /* UNSIGNED_BYTE */, 0x8D00 /* STENCIL_ATT */, FALSE },
    };
    GLint old_tex = 0, old_dfb = 0, old_rfb = 0, old_prog = 0, old_sm = ~0, old_smb = ~0, old_act = 0x84C0, old_rect = 0;
    GLboolean old_sc = GL_FALSE, old_disc = GL_FALSE;
    BOOL ok = FALSE;
    int i;

    if (!rcs || rcs->hilite_gpu_failed || !hilite_gl_ready()) return FALSE;
    if (rcs->hilite_init_done && rcs->hilite_w >= w && rcs->hilite_h >= h) return TRUE;

    r_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &old_dfb);
    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &old_rfb);
    r_glGetIntegerv(0x84E0 /* GL_ACTIVE_TEXTURE */, &old_act);
    hgl.ActiveTexture(0x84C0 /* GL_TEXTURE0 */);
    r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
    r_glGetIntegerv(0x84F6 /* GL_TEXTURE_BINDING_RECTANGLE */, &old_rect);
    r_glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &old_prog);
    r_glGetIntegerv(0x0B98 /* GL_STENCIL_WRITEMASK */, &old_sm);
    r_glGetIntegerv(0x8CA5 /* GL_STENCIL_BACK_WRITEMASK */, &old_smb);
    old_sc = hgl.IsEnabled(0x0C11 /* GL_SCISSOR_TEST */);
    old_disc = hgl.IsEnabled(0x8C89 /* GL_RASTERIZER_DISCARD */);
    while (r_glGetError() != GL_NO_ERROR) {}

    if (!rcs->hilite_init_done)
    {
        static const char *vs150 =
            "#version 150 compatibility\n"
            "void main() {\n"
            "  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);\n"
            "  gl_Position = vec4(p, 0.0, 1.0);\n"
            "}\n";
        static const char *fs150 =
            "#version 150 compatibility\n"
            "uniform usampler2D uStencil;\n"
            "out vec4 outColor;\n"
            "void main() {\n"
            "  uint s = texelFetch(uStencil, ivec2(gl_FragCoord.xy), 0).r;\n"
            "  outColor = vec4(float(s) / 255.0, 0.0, 0.0, 1.0);\n"
            "}\n";
        static const char *vs330 =
            "#version 330 core\n"
            "void main() {\n"
            "  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);\n"
            "  gl_Position = vec4(p, 0.0, 1.0);\n"
            "}\n";
        static const char *fs330 =
            "#version 330 core\n"
            "uniform usampler2D uStencil;\n"
            "out vec4 outColor;\n"
            "void main() {\n"
            "  uint s = texelFetch(uStencil, ivec2(gl_FragCoord.xy), 0).r;\n"
            "  outColor = vec4(float(s) / 255.0, 0.0, 0.0, 1.0);\n"
            "}\n";
        GLint loc;
        GLuint probe_tex = 0;

        rcs->hilite_prog = hilite_compile_prog(vs150, fs150);
        if (!rcs->hilite_prog) rcs->hilite_prog = hilite_compile_prog(vs330, fs330);
        if (!rcs->hilite_prog) goto fail;
        hgl.UseProgram(rcs->hilite_prog);
        loc = hgl.GetUniformLocation(rcs->hilite_prog, "uStencil");
        if (loc >= 0) hgl.Uniform1i(loc, 0);

        hgl.GenVertexArrays(1, &rcs->hilite_vao);
        hgl.GenFramebuffers(1, &rcs->hilite_stencil_fbo);
        hgl.GenFramebuffers(1, &rcs->hilite_dst_fbo);
        hgl.GenTextures(1, &rcs->hilite_stencil_tex);
        if (!rcs->hilite_vao || !rcs->hilite_stencil_fbo || !rcs->hilite_dst_fbo || !rcs->hilite_stencil_tex)
            goto fail;

        /* Verify GL_RED GL_TEXTURE_RECTANGLE can be rendered into before trusting the fast path. */
        hgl.GenTextures(1, &probe_tex);
        r_glBindTexture(0x84F5 /* GL_TEXTURE_RECTANGLE */, probe_tex);
        r_glTexImage2D(0x84F5, 0, 0x1903 /* GL_RED */, 1, 1, 0, 0x1903, GL_UNSIGNED_BYTE, NULL);
        hgl.BindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, rcs->hilite_dst_fbo);
        hgl.FramebufferTexture2D(0x8CA9, 0x8CE0 /* COLOR_ATT0 */, 0x84F5, probe_tex, 0);
        r_glDrawBuffer(0x8CE0);
        if (hgl.CheckFramebufferStatus(0x8CA9) != 0x8CD5 /* COMPLETE */)
        {
            hgl.FramebufferTexture2D(0x8CA9, 0x8CE0, 0x84F5, 0, 0);
            hgl.DeleteTextures(1, &probe_tex);
            goto fail;
        }
        hgl.FramebufferTexture2D(0x8CA9, 0x8CE0, 0x84F5, 0, 0);
        hgl.DeleteTextures(1, &probe_tex);
        rcs->hilite_dst_tex = 0;

        /* Probe compatible stencil attachment format with a 1x1 blit from the default framebuffer. */
        if (old_sc) r_glDisable(0x0C11);
        if (old_disc) r_glDisable(0x8C89);
        r_glStencilMask(~0u);
        r_glBindTexture(GL_TEXTURE_2D, rcs->hilite_stencil_tex);
        hilite_setup_stencil_tex_params();
        hgl.BindFramebuffer(GL_READ_FRAMEBUFFER_, (GLuint)old_rfb);
        hgl.BindFramebuffer(0x8CA9, rcs->hilite_stencil_fbo);
        for (i = 0; i < (int)ARRAYSIZE(cands); i++)
        {
            GLenum err;
            while (r_glGetError() != GL_NO_ERROR) {}
            r_glTexImage2D(GL_TEXTURE_2D, 0, cands[i].ifmt, w, h, 0, cands[i].fmt, cands[i].type, NULL);
            if (cands[i].set_mode)
                hgl.TexParameteri(GL_TEXTURE_2D, 0x90EA /* GL_DEPTH_STENCIL_TEXTURE_MODE */, 0x1901 /* GL_STENCIL_INDEX */);
            hgl.FramebufferTexture2D(0x8CA9, 0x821A, GL_TEXTURE_2D, 0, 0);
            hgl.FramebufferTexture2D(0x8CA9, 0x8D00, GL_TEXTURE_2D, 0, 0);
            hgl.FramebufferTexture2D(0x8CA9, cands[i].attach, GL_TEXTURE_2D, rcs->hilite_stencil_tex, 0);
            if (hgl.CheckFramebufferStatus(0x8CA9) != 0x8CD5) continue;
            hgl.BlitFramebuffer(0, 0, 1, 1, 0, 0, 1, 1, 0x0400 /* GL_STENCIL_BUFFER_BIT */, 0x2600 /* NEAREST */);
            err = r_glGetError();
            if (err == GL_NO_ERROR)
            {
                rcs->hilite_stencil_fmt = cands[i].ifmt;
                rcs->hilite_stencil_attach = cands[i].attach;
                rcs->hilite_w = w;
                rcs->hilite_h = h;
                rcs->hilite_init_done = TRUE;
                TRACE("fast_hilite initialized: stencil fmt %#x (%dx%d)\n", cands[i].ifmt, w, h);
                ok = TRUE;
                break;
            }
        }
        if (!ok) goto fail;
    }
    else
    {
        GLsizei nw = w > rcs->hilite_w ? w : rcs->hilite_w;
        GLsizei nh = h > rcs->hilite_h ? h : rcs->hilite_h;
        GLenum fmt = (rcs->hilite_stencil_fmt == 0x8D48) ? 0x1901 : 0x84F9;
        GLenum type = (rcs->hilite_stencil_fmt == 0x8D48) ? 0x1401 :
                      (rcs->hilite_stencil_fmt == 0x8CAD ? 0x8DAD : 0x84FA);
        r_glBindTexture(GL_TEXTURE_2D, rcs->hilite_stencil_tex);
        r_glTexImage2D(GL_TEXTURE_2D, 0, rcs->hilite_stencil_fmt, nw, nh, 0, fmt, type, NULL);
        rcs->hilite_w = nw;
        rcs->hilite_h = nh;
        ok = TRUE;
    }
    goto restore;

fail:
    rcs->hilite_gpu_failed = TRUE;
    TRACE("fast_hilite unavailable on this context; falling back to CPU glReadPixels\n");
    if (rcs->hilite_stencil_fbo) { hgl.DeleteFramebuffers(1, &rcs->hilite_stencil_fbo); rcs->hilite_stencil_fbo = 0; }
    if (rcs->hilite_dst_fbo) { hgl.DeleteFramebuffers(1, &rcs->hilite_dst_fbo); rcs->hilite_dst_fbo = 0; }
    if (rcs->hilite_stencil_tex) { hgl.DeleteTextures(1, &rcs->hilite_stencil_tex); rcs->hilite_stencil_tex = 0; }
    if (rcs->hilite_vao) { hgl.DeleteVertexArrays(1, &rcs->hilite_vao); rcs->hilite_vao = 0; }
    if (rcs->hilite_prog) { hgl.DeleteProgram(rcs->hilite_prog); rcs->hilite_prog = 0; }

restore:
    if (hgl.StencilMaskSeparate)
    {
        hgl.StencilMaskSeparate(0x0404 /* GL_FRONT */, (GLuint)old_sm);
        hgl.StencilMaskSeparate(0x0405 /* GL_BACK */, (GLuint)old_smb);
    }
    else
        r_glStencilMask((GLuint)old_sm);
    if (old_sc) r_glEnable(0x0C11); else r_glDisable(0x0C11);
    if (old_disc) r_glEnable(0x8C89); else r_glDisable(0x8C89);
    hgl.UseProgram((GLuint)old_prog);
    r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    r_glBindTexture(0x84F5, (GLuint)old_rect);
    hgl.ActiveTexture((GLenum)old_act);
    hgl.BindFramebuffer(GL_READ_FRAMEBUFFER_, (GLuint)old_rfb);
    hgl.BindFramebuffer(0x8CA9, (GLuint)old_dfb);
    while (r_glGetError() != GL_NO_ERROR) {}
    return ok;
}

void APIENTRY glBindTexture(GLenum target, GLuint tex)
{
    if (ui_trace.on) ui_trace_gl("glBindTexture", __builtin_return_address(0));
    if (vp_scale_half || readpix_cache || fast_hilite)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st)
        {
            if (target == GL_TEXTURE_2D) st->cur_tex2d = tex;
            else if (target == 0x84F5 /* GL_TEXTURE_RECTANGLE */) st->cur_tex_rect = tex;
        }
    }
    r_glBindTexture(target, tex);
}

void APIENTRY glDeleteTextures(GLsizei n, const GLuint *textures)
{
    if (textures && n > 0 && (readpix_cache || fast_hilite))
    {
        struct rc_state *rcs = cur_rc_state();
        GLsizei i;
        for (i = 0; i < n; i++)
        {
            if (fast_hilite && rcs) rect_tex_forget(rcs, textures[i]);
            if (readpix_cache) rpix_invalidate_tex(textures[i]);
        }
    }
    r_glDeleteTextures(n, textures);
}

static BOOL matches_viewport_size(struct gl_scale_state *st, GLsizei w, GLsizei h)
{
    RECT rc;
    HWND hwnd;
    if (w <= 0 || h <= 0) return FALSE;
    if (st && st->has_vp && w == st->app_vp[2] && h == st->app_vp[3]) return TRUE;
    hwnd = WindowFromDC(r_GetCurrentDC());
    if (hwnd && (orig_GetClientRect ? orig_GetClientRect : GetClientRect)(hwnd, &rc))
        return w == (rc.right - rc.left) && h == (rc.bottom - rc.top);
    return FALSE;
}

void APIENTRY glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height,
                           GLint border, GLenum format, GLenum type, const void *pixels)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;
    if (fast_hilite && rcs && rcs->pending_stencil_valid)
    {
        BOOL match = (target == 0x84F5 /* GL_TEXTURE_RECTANGLE */ && level == 0 && border == 0 &&
                      (internalformat == 0x1903 /* GL_RED */ || internalformat == 0x8229 /* GL_R8 */) &&
                      format == 0x1903 && type == GL_UNSIGNED_BYTE &&
                      width == rcs->pending_stencil_w && height == rcs->pending_stencil_h &&
                      pixels == rcs->pending_stencil_ptr);
        rcs->pending_stencil_valid = FALSE;
        if (match && rcs->hilite_init_done && !rcs->hilite_gpu_failed)
        {
            GLuint dst_tex = st->cur_tex_rect;
            GLint old_dfb = 0, old_prog = 0, old_vao = 0, old_act = 0x84C0, old_tex2d = 0, old_vp[4] = { 0 };
            GLboolean old_sc, old_depth, old_st, old_blend, old_cull, old_lop, old_disc, old_srgb, old_cm[4];
            if (!dst_tex) r_glGetIntegerv(0x84F6 /* GL_TEXTURE_BINDING_RECTANGLE */, (GLint *)&dst_tex);
            if (!rect_tex_matches(rcs, dst_tex, (GLenum)internalformat, width, height))
            {
                r_glTexImage2D(target, 0, 0x1903, width, height, 0, 0x1903, GL_UNSIGNED_BYTE, NULL);
                rect_tex_record(rcs, dst_tex, (GLenum)internalformat, width, height);
            }
            r_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &old_dfb);
            r_glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &old_prog);
            r_glGetIntegerv(0x85B5 /* GL_VERTEX_ARRAY_BINDING */, &old_vao);
            r_glGetIntegerv(0x84E0 /* GL_ACTIVE_TEXTURE */, &old_act);
            hgl.ActiveTexture(0x84C0 /* GL_TEXTURE0 */);
            r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex2d);
            r_glGetIntegerv(0x0BA2 /* GL_VIEWPORT */, old_vp);
            old_sc = hgl.IsEnabled(0x0C11);
            old_depth = hgl.IsEnabled(0x0B71);
            old_st = hgl.IsEnabled(0x0B90);
            old_blend = hgl.IsEnabled(0x0BE2);
            old_cull = hgl.IsEnabled(0x0B44);
            old_lop = hgl.IsEnabled(0x0BF2);
            old_disc = hgl.IsEnabled(0x8C89);
            old_srgb = hgl.IsEnabled(0x8DB9);
            hgl.GetBooleanv(0x0C23 /* GL_COLOR_WRITEMASK */, old_cm);

            hgl.BindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, rcs->hilite_dst_fbo);
            if (rcs->hilite_dst_tex != dst_tex)
            {
                hgl.FramebufferTexture2D(0x8CA9, 0x8CE0 /* COLOR_ATT0 */, 0x84F5, dst_tex, 0);
                rcs->hilite_dst_tex = dst_tex;
            }
            r_glViewport(0, 0, width, height);
            if (old_sc) r_glDisable(0x0C11);
            if (old_depth) r_glDisable(0x0B71);
            if (old_st) r_glDisable(0x0B90);
            if (old_blend) r_glDisable(0x0BE2);
            if (old_cull) r_glDisable(0x0B44);
            if (old_lop) r_glDisable(0x0BF2);
            if (old_disc) r_glDisable(0x8C89);
            if (old_srgb) r_glDisable(0x8DB9);
            r_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            hgl.UseProgram(rcs->hilite_prog);
            hgl.BindVertexArray(rcs->hilite_vao);
            r_glBindTexture(GL_TEXTURE_2D, rcs->hilite_stencil_tex);
            r_glDrawArrays(GL_TRIANGLES, 0, 3);

            r_glColorMask(old_cm[0], old_cm[1], old_cm[2], old_cm[3]);
            if (old_sc) r_glEnable(0x0C11);
            if (old_depth) r_glEnable(0x0B71);
            if (old_st) r_glEnable(0x0B90);
            if (old_blend) r_glEnable(0x0BE2);
            if (old_cull) r_glEnable(0x0B44);
            if (old_lop) r_glEnable(0x0BF2);
            if (old_disc) r_glEnable(0x8C89);
            if (old_srgb) r_glEnable(0x8DB9);
            r_glViewport(old_vp[0], old_vp[1], old_vp[2], old_vp[3]);
            r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex2d);
            hgl.ActiveTexture((GLenum)old_act);
            hgl.BindVertexArray((GLuint)old_vao);
            hgl.UseProgram((GLuint)old_prog);
            hgl.BindFramebuffer(0x8CA9, (GLuint)old_dfb);
            if (perf) InterlockedIncrement(&perf_hilite_fast);
            return;
        }
    }
    if (is_scaled_ctx() && target == GL_TEXTURE_2D && level == 0)
    {
        if (pixels == NULL && matches_viewport_size(st, width, height))
        {
            width = (width + 1) >> 1;
            height = (height + 1) >> 1;
            if (st && st->cur_tex2d) id_set_set(&tex_scaled, st->cur_tex2d, TRUE);
        }
        else if (st && st->cur_tex2d)
            id_set_set(&tex_scaled, st->cur_tex2d, FALSE);
    }
    if (fast_hilite && rcs && target == 0x84F5 && level == 0 && border == 0 && st->cur_tex_rect)
        rect_tex_record(rcs, st->cur_tex_rect, (GLenum)internalformat, width, height);
    r_glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
    if (readpix_cache && target == GL_TEXTURE_2D)
    {
        if (st && st->cur_tex2d) rpix_invalidate_tex(st->cur_tex2d);
    }
}

void APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                              GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)
{
    r_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
    if (readpix_cache && target == GL_TEXTURE_2D)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && st->cur_tex2d) rpix_invalidate_tex(st->cur_tex2d);
    }
}

void APIENTRY glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat,
                               GLint x, GLint y, GLsizei width, GLsizei height, GLint border)
{
    if (fast_hilite && is_wmgl && !current_md() && target == 0x84F5 /* GL_TEXTURE_RECTANGLE */ &&
        level == 0 && border == 0)
    {
        struct gl_scale_state *st = cur_glstate();
        struct rc_state *rcs = st ? st->rcs : NULL;
        if (rcs && st->cur_tex_rect)
        {
            if (rect_tex_matches(rcs, st->cur_tex_rect, internalformat, width, height))
            {
                r_glCopyTexSubImage2D(target, 0, 0, 0, x, y, width, height);
                if (perf) InterlockedIncrement(&perf_hilite_reuse);
                return;
            }
            r_glCopyTexImage2D(target, level, internalformat, x, y, width, height, border);
            rect_tex_record(rcs, st->cur_tex_rect, internalformat, width, height);
            return;
        }
    }
    r_glCopyTexImage2D(target, level, internalformat, x, y, width, height, border);
    if (readpix_cache && target == GL_TEXTURE_2D)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && st->cur_tex2d) rpix_invalidate_tex(st->cur_tex2d);
    }
}

void APIENTRY glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                                  GLint x, GLint y, GLsizei width, GLsizei height)
{
    r_glCopyTexSubImage2D(target, level, xoffset, yoffset, x, y, width, height);
    if (readpix_cache && target == GL_TEXTURE_2D)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st && st->cur_tex2d) rpix_invalidate_tex(st->cur_tex2d);
    }
}

__attribute__((target("ssse3")))
static void pack_bgra_to_bgr_ssse3(const BYTE *s, BYTE *d, int w)
{
    /* Pack 16 BGRA pixels (64B) into 3 non-overlapping 16B BGR stores (48B) to avoid Rosetta store-forwarding stalls. */
    const __m128i m0a = _mm_setr_epi8(0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1);
    const __m128i m0b = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0, 1, 2, 4);
    const __m128i m1a = _mm_setr_epi8(5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i m1b = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 0, 1, 2, 4, 5, 6, 8, 9);
    const __m128i m2a = _mm_setr_epi8(10, 12, 13, 14, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i m2b = _mm_setr_epi8(-1, -1, -1, -1, 0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14);

    while (w >= 16)
    {
        __m128i v0 = _mm_loadu_si128((const __m128i *)(s + 0));
        __m128i v1 = _mm_loadu_si128((const __m128i *)(s + 16));
        __m128i v2 = _mm_loadu_si128((const __m128i *)(s + 32));
        __m128i v3 = _mm_loadu_si128((const __m128i *)(s + 48));
        __m128i out0 = _mm_or_si128(_mm_shuffle_epi8(v0, m0a), _mm_shuffle_epi8(v1, m0b));
        __m128i out1 = _mm_or_si128(_mm_shuffle_epi8(v1, m1a), _mm_shuffle_epi8(v2, m1b));
        __m128i out2 = _mm_or_si128(_mm_shuffle_epi8(v2, m2a), _mm_shuffle_epi8(v3, m2b));
        _mm_storeu_si128((__m128i *)(d + 0), out0);
        _mm_storeu_si128((__m128i *)(d + 16), out1);
        _mm_storeu_si128((__m128i *)(d + 32), out2);
        s += 64;
        d += 48;
        w -= 16;
    }
    while (w--)
    {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        s += 4;
        d += 3;
    }
}

#define BGR_PACK_WORKERS 3
struct bgr_pack_slice
{
    const BYTE *src_base;
    BYTE *dst_base;
    size_t src_stride;
    size_t dst_stride;
    int w;
    int y0;
    int y1;
};

static struct bgr_pack_slice bgr_slices[BGR_PACK_WORKERS];
static PTP_WORK bgr_works[BGR_PACK_WORKERS];
static BOOL bgr_pool_ready;

static VOID CALLBACK bgr_pack_work_cb(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WORK work)
{
    const struct bgr_pack_slice *sl = (const struct bgr_pack_slice *)ctx;
    int dy;
    (void)inst; (void)work;
    for (dy = sl->y0; dy < sl->y1; dy++)
    {
        pack_bgra_to_bgr_ssse3(sl->src_base + (size_t)dy * sl->src_stride,
                               sl->dst_base + (size_t)dy * sl->dst_stride,
                               sl->w);
    }
}

static BOOL readpixels_bgr_fast(GLint x, GLint y, GLsizei w, GLsizei h, void *pixels)
{
    GLint pack_buf = 0, align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
    size_t need, row_px, src_stride, dst_stride;
    BYTE *dst_base;
    int dy;

    if (!fast_bgr || !is_wmgl || !pixels || w <= 0 || h <= 0) return FALSE;
    r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
    if (pack_buf) return FALSE;

    need = (size_t)w * (size_t)h * 4;
    EnterCriticalSection(&bgr_lock);
    if (need > bgr_scratch_cap)
    {
        BYTE *nb = realloc(bgr_scratch, need);
        if (!nb) { LeaveCriticalSection(&bgr_lock); return FALSE; }
        bgr_scratch = nb;
        bgr_scratch_cap = need;
    }

    r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
    r_glGetIntegerv(GL_PACK_ROW_LENGTH_, &row_len);
    r_glGetIntegerv(GL_PACK_SKIP_ROWS_, &skip_rows);
    r_glGetIntegerv(GL_PACK_SKIP_PIXELS_, &skip_px);
    if (align != 4) r_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    if (row_len != 0) r_glPixelStorei(GL_PACK_ROW_LENGTH_, 0);
    if (skip_rows != 0) r_glPixelStorei(GL_PACK_SKIP_ROWS_, 0);
    if (skip_px != 0) r_glPixelStorei(GL_PACK_SKIP_PIXELS_, 0);
    r_glReadPixels(x, y, w, h, GL_BGRA, GL_UNSIGNED_BYTE, bgr_scratch);
    if (align != 4) r_glPixelStorei(GL_PACK_ALIGNMENT, align);
    if (row_len != 0) r_glPixelStorei(GL_PACK_ROW_LENGTH_, row_len);
    if (skip_rows != 0) r_glPixelStorei(GL_PACK_SKIP_ROWS_, skip_rows);
    if (skip_px != 0) r_glPixelStorei(GL_PACK_SKIP_PIXELS_, skip_px);

    row_px = (row_len > 0) ? (size_t)row_len : (size_t)w;
    src_stride = (size_t)w * 4;
    dst_stride = row_px * 3;
    if (align > 1) dst_stride = (dst_stride + (size_t)align - 1) & ~((size_t)align - 1);
    dst_base = (BYTE *)pixels + (size_t)skip_rows * dst_stride + (size_t)skip_px * 3;

    if ((size_t)w * (size_t)h >= 524288 && h >= 16 && !process_exiting())
    {
        int i;
        if (!bgr_pool_ready)
        {
            bgr_pool_ready = TRUE;
            for (i = 0; i < BGR_PACK_WORKERS; i++)
            {
                bgr_works[i] = CreateThreadpoolWork(bgr_pack_work_cb, &bgr_slices[i], NULL);
                if (!bgr_works[i]) bgr_pool_ready = FALSE;
            }
            if (!bgr_pool_ready)
            {
                for (i = 0; i < BGR_PACK_WORKERS; i++)
                {
                    if (bgr_works[i]) { CloseThreadpoolWork(bgr_works[i]); bgr_works[i] = NULL; }
                }
            }
        }
        if (bgr_pool_ready)
        {
            int chunk = h / (BGR_PACK_WORKERS + 1);
            for (i = 0; i < BGR_PACK_WORKERS; i++)
            {
                bgr_slices[i].src_base = bgr_scratch;
                bgr_slices[i].dst_base = dst_base;
                bgr_slices[i].src_stride = src_stride;
                bgr_slices[i].dst_stride = dst_stride;
                bgr_slices[i].w = w;
                bgr_slices[i].y0 = (i + 1) * chunk;
                bgr_slices[i].y1 = (i == BGR_PACK_WORKERS - 1) ? h : (i + 2) * chunk;
                SubmitThreadpoolWork(bgr_works[i]);
            }
            for (dy = 0; dy < chunk; dy++)
                pack_bgra_to_bgr_ssse3(bgr_scratch + (size_t)dy * src_stride, dst_base + (size_t)dy * dst_stride, w);
            for (i = 0; i < BGR_PACK_WORKERS; i++)
                WaitForThreadpoolWorkCallbacks(bgr_works[i], FALSE);
            LeaveCriticalSection(&bgr_lock);
            return TRUE;
        }
    }

    for (dy = 0; dy < h; dy++)
    {
        const BYTE *s = bgr_scratch + (size_t)dy * src_stride;
        BYTE *d = dst_base + (size_t)dy * dst_stride;
        pack_bgra_to_bgr_ssse3(s, d, w);
    }
    LeaveCriticalSection(&bgr_lock);
    return TRUE;
}

void APIENTRY glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *pixels)
{
    if (ui_trace.on) ui_trace_gl("glReadPixels", __builtin_return_address(0));
    struct gl_scale_state *st;
    BOOL use_fast_bgr = (format == GL_BGR && type == GL_UNSIGNED_BYTE);
    if ((format == 0x1902 /* GL_DEPTH_COMPONENT */ || format == 0x1901 /* GL_STENCIL_INDEX */ ||
         format == 0x84F9 /* GL_DEPTH_STENCIL */) && (st = cur_glstate()) && !st->read_fbo)
        window_depth_use(st, "glReadPixels");
    if (use_fast_bgr && ui_post.mod && is_wmgl && !x && !y && pixels && GetCurrentThreadId() == ui_idle.tid &&
        !current_md() && ui_post_read(__builtin_return_address(0), r_GetCurrentDC(), r_GetCurrentContext(), w, h,
                                      ui_idle.mod && (ui_idle.peek || ui_idle.quiet)))
        return;
    if (fast_hilite && is_wmgl && !current_md() && x == 0 && y == 0 && w >= 64 && h >= 64 &&
        format == 0x1901 /* GL_STENCIL_INDEX */ && type == GL_UNSIGNED_BYTE && pixels &&
        is_hilite_caller(__builtin_return_address(0)))
    {
        st = cur_glstate();
        if (st && st->rcs)
        {
            GLint pack_buf = 0;
            r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
            if (!pack_buf && hilite_ensure_ready(st->rcs, w, h))
            {
                GLuint src_rfb = st->read_fbo;
                GLboolean old_sc = hgl.IsEnabled(0x0C11);
                GLboolean old_disc = hgl.IsEnabled(0x8C89);
                GLint old_sm = ~0, old_smb = ~0;
                r_glGetIntegerv(0x0B98 /* GL_STENCIL_WRITEMASK */, &old_sm);
                r_glGetIntegerv(0x8CA5 /* GL_STENCIL_BACK_WRITEMASK */, &old_smb);
                if (old_sc) r_glDisable(0x0C11);
                if (old_disc) r_glDisable(0x8C89);
                r_glStencilMask(~0u);
                hgl.BindFramebuffer(GL_READ_FRAMEBUFFER_, src_rfb);
                hgl.BindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, st->rcs->hilite_stencil_fbo);
                hgl.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, 0x0400 /* GL_STENCIL_BUFFER_BIT */, 0x2600 /* NEAREST */);
                hgl.BindFramebuffer(0x8CA9, st->draw_fbo);
                if (hgl.StencilMaskSeparate)
                {
                    hgl.StencilMaskSeparate(0x0404 /* GL_FRONT */, (GLuint)old_sm);
                    hgl.StencilMaskSeparate(0x0405 /* GL_BACK */, (GLuint)old_smb);
                }
                else
                    r_glStencilMask((GLuint)old_sm);
                if (old_sc) r_glEnable(0x0C11);
                if (old_disc) r_glEnable(0x8C89);
                st->rcs->pending_stencil_valid = TRUE;
                st->rcs->pending_stencil_ptr = pixels;
                st->rcs->pending_stencil_w = w;
                st->rcs->pending_stencil_h = h;
                return;
            }
        }
    }
    /* Full-viewport depth readback cache for JRC::GetDepth (MEMDC_GL_DEPTH_CACHE=1). */
    if (depth_cache && is_wmgl && !current_md() && pixels &&
        format == 0x1902 /* GL_DEPTH_COMPONENT */ && type == 0x1406 /* GL_FLOAT */ &&
        w > 0 && h > 0 && w <= 64 && h <= 64)
    {
        GLint pack_buf = 0, row_len = 0, skip_rows = 0, skip_px = 0, align = 4;
        r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
        r_glGetIntegerv(GL_PACK_ROW_LENGTH_, &row_len);
        r_glGetIntegerv(GL_PACK_SKIP_ROWS_, &skip_rows);
        r_glGetIntegerv(GL_PACK_SKIP_PIXELS_, &skip_px);
        if (!pack_buf && row_len == 0 && skip_rows == 0 && skip_px == 0)
        {
            GLint rfb = 0, vp[4] = { 0 };
            struct gl_scale_state *dst = cur_glstate();
            HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
            HDC cur_dc = r_GetCurrentDC ? r_GetCurrentDC() : NULL;
            r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &rfb);
            r_glGetIntegerv(0x0BA2 /* GL_VIEWPORT */, vp);
            r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
            if (dst && vp[2] > 0 && vp[3] > 0 &&
                x >= vp[0] && y >= vp[1] && x + w <= vp[0] + vp[2] && y + h <= vp[1] + vp[3] &&
                (size_t)vp[2] * (size_t)vp[3] <= DEPTH_CACHE_MAX_FLOATS)
            {
                BOOL same_key, do_fill = FALSE;
                float *tmp = NULL;
                size_t tmp_cap = 0;
                size_t dst_stride = (size_t)w * sizeof(float);
                int dy;
                if (align > 1) dst_stride = (dst_stride + (size_t)align - 1u) & ~((size_t)align - 1u);
                if (!dst->depth_gen) dst->depth_gen = rpix_next_gen();

                EnterCriticalSection(&rpix_lock);
                same_key = (dcache.rc == cur_rc && dcache.dc == cur_dc && dcache.rfb == (GLuint)rfb &&
                            dcache.depth_gen == dst->depth_gen && dcache.vp_x == vp[0] && dcache.vp_y == vp[1] &&
                            dcache.vp_w == vp[2] && dcache.vp_h == vp[3]);
                if (same_key && dcache.valid && dcache.data)
                {
                    for (dy = 0; dy < h; dy++)
                        memcpy((BYTE *)pixels + (size_t)dy * dst_stride,
                               dcache.data + (size_t)(y - vp[1] + dy) * (size_t)vp[2] + (size_t)(x - vp[0]),
                               (size_t)w * sizeof(float));
                    LeaveCriticalSection(&rpix_lock);
                    if (perf || perf_ui) InterlockedIncrement(&perf_depth_hit);
                    return;
                }
                if (same_key && dcache.miss_count >= 1)
                {
                    do_fill = TRUE;
                    tmp = dcache.data;
                    tmp_cap = dcache.cap_floats;
                    dcache.data = NULL;
                    dcache.cap_floats = 0;
                    dcache.valid = FALSE;
                }
                else
                {
                    dcache.rc = cur_rc;
                    dcache.dc = cur_dc;
                    dcache.rfb = (GLuint)rfb;
                    dcache.depth_gen = dst->depth_gen;
                    dcache.vp_x = vp[0];
                    dcache.vp_y = vp[1];
                    dcache.vp_w = vp[2];
                    dcache.vp_h = vp[3];
                    dcache.valid = FALSE;
                    dcache.miss_count = 1;
                }
                LeaveCriticalSection(&rpix_lock);

                if (do_fill)
                {
                    size_t need = (size_t)vp[2] * (size_t)vp[3];
                    if (tmp_cap < need)
                    {
                        float *nt = (float *)realloc(tmp, need * sizeof(float));
                        if (!nt)
                        {
                            EnterCriticalSection(&rpix_lock);
                            if (!dcache.data) { dcache.data = tmp; dcache.cap_floats = tmp_cap; }
                            else free(tmp);
                            LeaveCriticalSection(&rpix_lock);
                            tmp = NULL;
                        }
                        else
                        {
                            tmp = nt;
                            tmp_cap = need;
                        }
                    }
                    if (tmp)
                    {
                        if (align != 4) r_glPixelStorei(GL_PACK_ALIGNMENT, 4);
                        r_glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1902, 0x1406, tmp);
                        if (align != 4) r_glPixelStorei(GL_PACK_ALIGNMENT, align);
                        for (dy = 0; dy < h; dy++)
                            memcpy((BYTE *)pixels + (size_t)dy * dst_stride,
                                   tmp + (size_t)(y - vp[1] + dy) * (size_t)vp[2] + (size_t)(x - vp[0]),
                                   (size_t)w * sizeof(float));
                        EnterCriticalSection(&rpix_lock);
                        free(dcache.data);
                        dcache.data = tmp;
                        dcache.cap_floats = tmp_cap;
                        dcache.rc = cur_rc;
                        dcache.dc = cur_dc;
                        dcache.rfb = (GLuint)rfb;
                        dcache.depth_gen = dst->depth_gen;
                        dcache.vp_x = vp[0];
                        dcache.vp_y = vp[1];
                        dcache.vp_w = vp[2];
                        dcache.vp_h = vp[3];
                        dcache.miss_count = 2;
                        dcache.valid = TRUE;
                        LeaveCriticalSection(&rpix_lock);
                        if (perf || perf_ui) InterlockedIncrement(&perf_depth_miss);
                        return;
                    }
                }
                if (perf || perf_ui) InterlockedIncrement(&perf_depth_miss);
                r_glReadPixels(x, y, w, h, format, type, pixels);
                return;
            }
        }
    }
    if (is_scaled_ctx() && (st = cur_glstate()) && fbo_is_scaled(st->read_fbo) && w > 0 && h > 0)
    {
        GLint pack_buf = 0;
        r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
        if (w == 1 && h == 1)
        {
            r_glReadPixels(x >> 1, y >> 1, 1, 1, format, type, pixels);
            return;
        }
        if (!pack_buf && pixels && (format == GL_RGBA || format == GL_BGRA) && type == GL_UNSIGNED_BYTE)
        {
            GLint align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
            GLint sx = x >> 1, sy = y >> 1;
            GLsizei sw = ((x + w + 1) >> 1) - sx, sh = ((y + h + 1) >> 1) - sy;
            BYTE *tmp;
            if (sw < 1) sw = 1;
            if (sh < 1) sh = 1;
            tmp = malloc((size_t)sw * sh * 4);
            if (tmp)
            {
                int dy, dx;
                size_t dst_stride;
                BYTE *dst = (BYTE *)pixels;
                r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
                r_glGetIntegerv(GL_PACK_ROW_LENGTH_, &row_len);
                r_glGetIntegerv(GL_PACK_SKIP_ROWS_, &skip_rows);
                r_glGetIntegerv(GL_PACK_SKIP_PIXELS_, &skip_px);
                r_glPixelStorei(GL_PACK_ALIGNMENT, 4);
                r_glPixelStorei(GL_PACK_ROW_LENGTH_, 0);
                r_glPixelStorei(GL_PACK_SKIP_ROWS_, 0);
                r_glPixelStorei(GL_PACK_SKIP_PIXELS_, 0);
                r_glReadPixels(sx, sy, sw, sh, format, type, tmp);
                r_glPixelStorei(GL_PACK_ALIGNMENT, align);
                r_glPixelStorei(GL_PACK_ROW_LENGTH_, row_len);
                r_glPixelStorei(GL_PACK_SKIP_ROWS_, skip_rows);
                r_glPixelStorei(GL_PACK_SKIP_PIXELS_, skip_px);
                dst_stride = (size_t)(row_len > 0 ? row_len : w) * 4;
                if (align > 1) dst_stride = (dst_stride + align - 1) & ~(size_t)(align - 1);
                dst += (size_t)skip_rows * dst_stride + (size_t)skip_px * 4;
                for (dy = 0; dy < h; dy++)
                {
                    int src_y = (((y + dy) >> 1) - sy);
                    const uint32_t *srow;
                    uint32_t *drow = (uint32_t *)(dst + (size_t)dy * dst_stride);
                    if (src_y < 0) src_y = 0;
                    if (src_y >= sh) src_y = sh - 1;
                    srow = (const uint32_t *)(tmp + (size_t)src_y * sw * 4);
                    for (dx = 0; dx < w; dx++)
                    {
                        int src_x = ((x + dx) >> 1) - sx;
                        if (src_x < 0) src_x = 0;
                        if (src_x >= sw) src_x = sw - 1;
                        drow[dx] = srow[src_x];
                    }
                }
                free(tmp);
                return;
            }
        }
        r_glReadPixels(x >> 1, y >> 1, (w + 1) >> 1, (h + 1) >> 1, format, type, pixels);
        return;
    }
    /* FBO content-generation CPU readback cache for static-scene 3D/Sketch overlays (e.g. dimensioning). */
    if (readpix_cache && is_wmgl && !current_md() && pixels && w >= 64 && h >= 64 &&
        (format == GL_BGR || format == GL_BGRA) && type == GL_UNSIGNED_BYTE)
    {
        GLint pack_buf = 0, row_len = 0, skip_rows = 0, skip_px = 0, align = 4;
        r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pack_buf);
        r_glGetIntegerv(GL_PACK_ROW_LENGTH_, &row_len);
        r_glGetIntegerv(GL_PACK_SKIP_ROWS_, &skip_rows);
        r_glGetIntegerv(GL_PACK_SKIP_PIXELS_, &skip_px);
        if (!pack_buf && row_len == 0 && skip_rows == 0 && skip_px == 0)
        {
            GLint rfb = 0, rb = GL_BACK;
            GLuint eff_fbo = 0;
            uint64_t eff_gen = 0;
            GLenum key_rb = 0;
            struct gl_scale_state *rst = cur_glstate();
            r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
            r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &rfb);
            r_glGetIntegerv(GL_READ_BUFFER, &rb);
            if (rfb != 0)
            {
                HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
                eff_fbo = (GLuint)rfb;
                eff_gen = rpix_get_or_init_fbo_gen(cur_rc, eff_fbo);
                key_rb = (GLenum)rb;
            }
            else if (rb == GL_BACK && rst)
            {
                if (rst->back_lineage_gen != 0 &&
                    x >= 0 && y >= 0 && x + w <= rst->back_lineage_w && y + h <= rst->back_lineage_h)
                {
                    eff_fbo = rst->back_lineage_fbo;
                    eff_gen = rst->back_lineage_gen;
                    key_rb = 0x8CE0; /* GL_COLOR_ATTACHMENT0 lineage */
                }
                else
                {
                    if (!rst->default_fb_gen) rst->default_fb_gen = rpix_next_gen();
                    eff_fbo = 0;
                    eff_gen = rst->default_fb_gen;
                    key_rb = GL_BACK;
                }
            }
            if (eff_gen != 0)
            {
                HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
                HDC cur_dc = r_GetCurrentDC ? r_GetCurrentDC() : NULL;
                size_t bpp = (format == GL_BGR) ? 3u : 4u;
                size_t row_bytes = (size_t)w * bpp;
                size_t total_bytes;
                if (align > 1) row_bytes = (row_bytes + (size_t)align - 1u) & ~((size_t)align - 1u);
                total_bytes = row_bytes * (size_t)h;
                if (total_bytes <= RPIX_SLOT_MAX_BYTES)
                {
                    LARGE_INTEGER ht0, ht1;
                    if (perf || perf_ui) QueryPerformanceCounter(&ht0);
                    if (rpix_cache_lookup(cur_rc, cur_dc, eff_fbo, eff_gen, key_rb,
                                          x, y, w, h, format, align, pixels, total_bytes))
                    {
                        if (perf || perf_ui)
                        {
                            QueryPerformanceCounter(&ht1);
                            InterlockedIncrement(&perf_rpix_hit);
                            InterlockedExchangeAdd64(&perf_rpix_hit_qpc, ht1.QuadPart - ht0.QuadPart);
                        }
                        return;
                    }
                    if (perf || perf_ui) InterlockedIncrement(&perf_rpix_miss);
                    if (perf)
                    {
                        LARGE_INTEGER t0, t1;
                        QueryPerformanceCounter(&t0);
                        if (!use_fast_bgr || !readpixels_bgr_fast(x, y, w, h, pixels))
                            r_glReadPixels(x, y, w, h, format, type, pixels);
                        QueryPerformanceCounter(&t1);
                        InterlockedIncrement(&perf_readpix_calls);
                        InterlockedExchangeAdd64(&perf_readpix_qpc, t1.QuadPart - t0.QuadPart);
                    }
                    else
                    {
                        if (!use_fast_bgr || !readpixels_bgr_fast(x, y, w, h, pixels))
                            r_glReadPixels(x, y, w, h, format, type, pixels);
                    }
                    rpix_cache_store(cur_rc, cur_dc, eff_fbo, eff_gen, key_rb,
                                     x, y, w, h, format, align, pixels, total_bytes);
                    return;
                }
            }
        }
    }
    if (perf)
    {
        static int rp_logged;
        LARGE_INTEGER t0, t1;
        double ms;
        QueryPerformanceCounter(&t0);
        if (!use_fast_bgr || !readpixels_bgr_fast(x, y, w, h, pixels))
            r_glReadPixels(x, y, w, h, format, type, pixels);
        QueryPerformanceCounter(&t1);
        InterlockedIncrement(&perf_readpix_calls);
        InterlockedExchangeAdd64(&perf_readpix_qpc, t1.QuadPart - t0.QuadPart);
        ms = perf_qpc_freq.QuadPart > 0 ? (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)perf_qpc_freq.QuadPart : 0.0;
        if (ms > 5.0 && rp_logged < 20)
        {
            GLint rfb = -1, rb = -1, pbo = -1, align = -1;
            rp_logged++;
            r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &rfb);
            r_glGetIntegerv(GL_READ_BUFFER, &rb);
            r_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING_, &pbo);
            r_glGetIntegerv(GL_PACK_ALIGNMENT, &align);
            fprintf(stderr, "memdc_gl readpix: (%d,%d %dx%d) fmt=%#x type=%#x rfb=%d rb=%#x pbo=%d align=%d -> %.2f ms\n",
                    x, y, w, h, format, type, rfb, rb, pbo, align, ms);
            fflush(stderr);
        }
    }
    else
    {
        if (!use_fast_bgr || !readpixels_bgr_fast(x, y, w, h, pixels))
            r_glReadPixels(x, y, w, h, format, type, pixels);
    }
}

static const char *buffer_name(GLenum b);

/* Diagnostics: XOR drawing (glLogicOp / GL_COLOR_LOGIC_OP), e.g. for selection rectangle and ghost lines. */
static void (APIENTRY *r_glLogicOp)(GLenum);
static void (APIENTRY *r_glEnable)(GLenum);
static void (APIENTRY *r_glDisable)(GLenum);

void APIENTRY glLogicOp(GLenum op)
{
    if (ui_trace.on) ui_trace_gl("glLogicOp", __builtin_return_address(0));
    static unsigned n;
    if (!debug) { r_glLogicOp(op); return; }
    counters[C_LOGICOP]++;
    if (++n <= 30 || n % 200 == 0)
        TRACE("glLogicOp #%u: %#x (draw buffer %s)\n", n, op, buffer_name(current_draw_buffer));
    r_glLogicOp(op);
}

static void log_logic_op(const char *was, GLenum cap)
{
    static unsigned n;
    if (cap != 0x0BF2 /* GL_COLOR_LOGIC_OP */ && cap != 0x0BF1 /* GL_INDEX_LOGIC_OP */) return;
    if (!strcmp(was, "glEnable")) counters[C_LOGIC_ON]++;
    if (debug && (++n <= 30 || n % 200 == 0))
        TRACE("%s(%s) #%u (draw buffer %s)\n", was, cap == 0x0BF2 ? "GL_COLOR_LOGIC_OP" : "GL_INDEX_LOGIC_OP", n,
              buffer_name(current_draw_buffer));
}

static void invalidate_tracked_gl_state(void)
{
    struct rc_state *rcs = cur_rc_state();
    if (rcs) rcs->state_valid = FALSE;
}

void APIENTRY glEnable(GLenum cap)
{
    if (ui_trace.on) ui_trace_gl("glEnable", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        if (cap == 0x0C11 /* GL_SCISSOR_TEST */) st->rcs->scissor_en = GL_TRUE;
        else if (cap == 0x8C89 /* GL_RASTERIZER_DISCARD */) st->rcs->discard_en = GL_TRUE;
        else if (cap == 0x8DB9 /* GL_FRAMEBUFFER_SRGB */) st->rcs->srgb_en = GL_TRUE;
    }
    if (cap == 0x0C11 /* GL_SCISSOR_TEST */)
    {
        struct memdc *md = current_md();
        if (md) md->scissor_enabled = TRUE;
    }
    if (!debug) { r_glEnable(cap); return; }
    log_logic_op("glEnable", cap);
    r_glEnable(cap);
}

void APIENTRY glDisable(GLenum cap)
{
    if (ui_trace.on) ui_trace_gl("glDisable", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        if (cap == 0x0C11 /* GL_SCISSOR_TEST */) st->rcs->scissor_en = GL_FALSE;
        else if (cap == 0x8C89 /* GL_RASTERIZER_DISCARD */) st->rcs->discard_en = GL_FALSE;
        else if (cap == 0x8DB9 /* GL_FRAMEBUFFER_SRGB */) st->rcs->srgb_en = GL_FALSE;
    }
    if (cap == 0x0C11 /* GL_SCISSOR_TEST */)
    {
        struct memdc *md = current_md();
        if (md) md->scissor_enabled = FALSE;
    }
    if (!debug) { r_glDisable(cap); return; }
    log_logic_op("glDisable", cap);
    r_glDisable(cap);
}

void APIENTRY glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        st->rcs->color_mask[0] = r;
        st->rcs->color_mask[1] = g;
        st->rcs->color_mask[2] = b;
        st->rcs->color_mask[3] = a;
    }
    r_glColorMask(r, g, b, a);
}

void APIENTRY glDepthMask(GLboolean flag)
{
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        st->rcs->depth_mask = flag;
        st->rcs->depth_mask_known = TRUE;
    }
    else if (st && st->list_mode == GL_COMPILE)
        lists_set_depth_mask = TRUE;
    r_glDepthMask(flag);
}

void APIENTRY glStencilMask(GLuint mask)
{
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        st->rcs->stencil_mask_front = mask;
        st->rcs->stencil_mask_back = mask;
    }
    r_glStencilMask(mask);
}

static void APIENTRY my_StencilMaskSeparate(GLenum face, GLuint mask)
{
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && st->list_mode != GL_COMPILE)
    {
        if (face == 0x0404 /* GL_FRONT */ || face == 0x0408 /* GL_FRONT_AND_BACK */)
            st->rcs->stencil_mask_front = mask;
        if (face == 0x0405 /* GL_BACK */ || face == 0x0408 /* GL_FRONT_AND_BACK */)
            st->rcs->stencil_mask_back = mask;
    }
    r_StencilMaskSeparate(face, mask);
}

static void (APIENTRY *r_glBegin)(GLenum);

/* Caller tracking: log each new call site (module+RVA) once, with current draw buffer.
 * Visual.dll RVA 0x1e05e0–0x1e6300 is HUDCamera::Display (view cube), see docs/selection-rect-and-viewcube.md. */
static void log_caller(const char *what, void *ret)
{
    static struct { HMODULE mod; DWORD rva; } seen[512];
    static unsigned count;
    HMODULE mod = NULL;
    char path[MAX_PATH], *name;
    DWORD rva;
    unsigned i;
    if (!debug) return;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)ret, &mod) || !mod)
        return;
    rva = (DWORD)((char *)ret - (char *)mod);
    for (i = 0; i < count; i++)
        if (seen[i].mod == mod && seen[i].rva == rva) return;
    if (count >= sizeof(seen) / sizeof(seen[0])) return;
    seen[count].mod = mod;
    seen[count].rva = rva;
    count++;
    if (!GetModuleFileNameA(mod, path, sizeof(path))) strcpy(path, "?");
    name = strrchr(path, '\\');
    TRACE("Caller %s: %s+%#lx (draw buffer %s)\n", what, name ? name + 1 : path, (unsigned long)rva,
          buffer_name(current_draw_buffer));
}

static int ist_hudcamera(void *ret)
{
    static char *visual;
    if (!visual) visual = (char *)GetModuleHandleA("Visual.dll");
    return visual && (char *)ret >= visual + 0x1e05e0 && (char *)ret < visual + 0x1e6300;
}

void APIENTRY glClear(GLbitfield mask)
{
    if (ui_trace.on) ui_trace_gl("glClear", __builtin_return_address(0));
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    if (!md) window_depth_clear(mask);
    depth_mark_dirty(TRUE, mask);
    r_glClear(mask);
}

void APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    if (ui_trace.on) ui_trace_gl("glDrawArrays", __builtin_return_address(0));
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glDrawArrays(mode, first, count);
}

void APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
    if (ui_trace.on) ui_trace_gl("glDrawElements", __builtin_return_address(0));
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glDrawElements(mode, count, type, indices);
}

static void APIENTRY my_DrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const GLvoid *indices)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glDrawRangeElements(mode, start, end, count, type, indices);
}

/* Draws and clears that programs only get from wglGetProcAddress: the read-back caches have to know about them too. */
static void mark_draw(void)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
}

#define EXT_DRAWS \
    X(glMultiDrawArrays, (GLenum mode, const GLint *first, const GLsizei *count, GLsizei n), (mode, first, count, n)) \
    X(glMultiDrawElements, (GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei n), \
      (mode, count, type, indices, n)) \
    X(glDrawArraysInstanced, (GLenum mode, GLint first, GLsizei count, GLsizei n), (mode, first, count, n)) \
    X(glDrawElementsInstanced, (GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei n), \
      (mode, count, type, indices, n)) \
    X(glDrawElementsBaseVertex, (GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base), \
      (mode, count, type, indices, base)) \
    X(glDrawRangeElementsBaseVertex, (GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, \
      const void *indices, GLint base), (mode, start, end, count, type, indices, base)) \
    X(glClearBufferfv, (GLenum buffer, GLint index, const GLfloat *value), (buffer, index, value)) \
    X(glClearBufferfi, (GLenum buffer, GLint index, GLfloat depth, GLint stencil), (buffer, index, depth, stencil))

#define X(name, params, args) \
static void (APIENTRY *r_##name)params; \
static void APIENTRY my_##name params { mark_draw(); r_##name args; }
EXT_DRAWS
#undef X

static PROC ext_draw_proc(const char *name, PROC p)
{
    size_t len;
    if (!p) return NULL;
#define X(fn, params, args) \
    len = strlen(#fn); \
    if (!strncmp(name, #fn, len) && (!name[len] || !strcmp(name + len, "ARB") || !strcmp(name + len, "EXT"))) \
    { \
        if (!r_##fn) r_##fn = (void *)p; \
        return (PROC)my_##fn; \
    }
    EXT_DRAWS
#undef X
    return NULL;
}

void APIENTRY glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glRectf(x1, y1, x2, y2);
}

void APIENTRY glRectd(GLdouble x1, GLdouble y1, GLdouble x2, GLdouble y2)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glRectd(x1, y1, x2, y2);
}

void APIENTRY glRecti(GLint x1, GLint y1, GLint x2, GLint y2)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glRecti(x1, y1, x2, y2);
}

void APIENTRY glBitmap(GLsizei width, GLsizei height, GLfloat xorig, GLfloat yorig, GLfloat xmove, GLfloat ymove, const GLubyte *bitmap)
{
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    r_glBitmap(width, height, xorig, yorig, xmove, ymove, bitmap);
}

void APIENTRY glBegin(GLenum mode)
{
    if (ui_trace.on) ui_trace_gl("glBegin", __builtin_return_address(0));
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    if (!debug)
    {
        r_glBegin(mode);
        return;
    }
    if (mode == GL_POINTS) counters[C_BEGIN_POINTS]++;
    else if (mode == GL_LINES || mode == GL_LINE_LOOP || mode == GL_LINE_STRIP) counters[C_BEGIN_LINES]++;
    else counters[C_BEGIN_FACES]++;
    if (ist_hudcamera(__builtin_return_address(0)))
    {
        counters[C_HUD_CUBE]++;
        if (drawing_to_front()) counters[C_HUD_CUBE_FRONT]++;
    }
    log_caller("glBegin", __builtin_return_address(0));
    log_summary();
    r_glBegin(mode);
}

void APIENTRY glCopyPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum type)
{
    if (ui_trace.on) ui_trace_gl("glCopyPixels", __builtin_return_address(0));
    struct gl_scale_state *st;
    struct memdc *md = current_md();
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    if (!debug)
    {
        if (is_scaled_ctx() && (st = cur_glstate()) && fbo_is_scaled(st->read_fbo) && w > 0 && h > 0)
            apply_scaled_rect(x, y, w, h, 1, &x, &y, &w, &h);
        r_glCopyPixels(x, y, w, h, type);
        if (drawing_to_front())
        {
            if (front_flush) { r_glFlush(); front_dirty = FALSE; }
            else mark_front_dirty();
        }
        return;
    }
    counters[C_COPYPIX]++;
    log_caller("glCopyPixels", __builtin_return_address(0));
    if (is_scaled_ctx() && (st = cur_glstate()) && fbo_is_scaled(st->read_fbo) && w > 0 && h > 0)
        apply_scaled_rect(x, y, w, h, 1, &x, &y, &w, &h);
    r_glCopyPixels(x, y, w, h, type);
    after_front_op("glCopyPixels");
}

#ifndef GL_PIXEL_UNPACK_BUFFER_BINDING_
#define GL_PIXEL_UNPACK_BUFFER_BINDING_ 0x88EF
#endif
#ifndef GL_UNPACK_ROW_LENGTH_
#define GL_UNPACK_ROW_LENGTH_ 0x0CF2
#endif
#ifndef GL_UNPACK_SKIP_ROWS_
#define GL_UNPACK_SKIP_ROWS_ 0x0CF3
#endif
#ifndef GL_UNPACK_SKIP_PIXELS_
#define GL_UNPACK_SKIP_PIXELS_ 0x0CF4
#endif

__attribute__((target("ssse3")))
static void unpack_bgr_to_bgra_ssse3(const BYTE *s, BYTE *d, int w)
{
    const __m128i mask = _mm_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1);
    const __m128i alpha = _mm_set1_epi32((int)0xFF000000u);
    while (w >= 6)
    {
        __m128i v = _mm_loadu_si128((const __m128i *)s);
        __m128i p = _mm_or_si128(_mm_shuffle_epi8(v, mask), alpha);
        _mm_storeu_si128((__m128i *)d, p);
        s += 12;
        d += 16;
        w -= 4;
    }
    while (w--)
    {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = 0xFF;
        s += 3;
        d += 4;
    }
}

static BOOL drawpixels_bgr_fast(GLsizei w, GLsizei h, const void *pixels)
{
    GLint unpack_buf = 0, align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
    size_t need, row_px, src_stride;
    const BYTE *src_base;
    int dy;

    if (!fast_bgr || !is_wmgl || !pixels || w <= 0 || h <= 0) return FALSE;
    r_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING_, &unpack_buf);
    if (unpack_buf) return FALSE;

    need = (size_t)w * (size_t)h * 4;
    EnterCriticalSection(&bgr_lock);
    if (need > bgr_scratch_cap)
    {
        BYTE *nb = realloc(bgr_scratch, need);
        if (!nb) { LeaveCriticalSection(&bgr_lock); return FALSE; }
        bgr_scratch = nb;
        bgr_scratch_cap = need;
    }

    r_glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    r_glGetIntegerv(GL_UNPACK_ROW_LENGTH_, &row_len);
    r_glGetIntegerv(GL_UNPACK_SKIP_ROWS_, &skip_rows);
    r_glGetIntegerv(GL_UNPACK_SKIP_PIXELS_, &skip_px);

    row_px = (row_len > 0) ? (size_t)row_len : (size_t)w;
    src_stride = row_px * 3;
    if (align > 1) src_stride = (src_stride + (size_t)align - 1) & ~((size_t)align - 1);
    src_base = (const BYTE *)pixels + (size_t)skip_rows * src_stride + (size_t)skip_px * 3;

    for (dy = 0; dy < h; dy++)
    {
        const BYTE *s = src_base + (size_t)dy * src_stride;
        BYTE *d = bgr_scratch + (size_t)dy * (size_t)w * 4;
        unpack_bgr_to_bgra_ssse3(s, d, w);
    }

    r_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    r_glPixelStorei(GL_UNPACK_ROW_LENGTH_, 0);
    r_glPixelStorei(GL_UNPACK_SKIP_ROWS_, 0);
    r_glPixelStorei(GL_UNPACK_SKIP_PIXELS_, 0);
    r_glDrawPixels(w, h, GL_BGRA, GL_UNSIGNED_BYTE, bgr_scratch);
    r_glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    r_glPixelStorei(GL_UNPACK_ROW_LENGTH_, row_len);
    r_glPixelStorei(GL_UNPACK_SKIP_ROWS_, skip_rows);
    r_glPixelStorei(GL_UNPACK_SKIP_PIXELS_, skip_px);
    LeaveCriticalSection(&bgr_lock);
    return TRUE;
}

static BOOL drawpix_ensure_ready(struct rc_state *rcs, GLsizei w, GLsizei h)
{
    GLsizei tw = (w + 63) & ~63;
    GLsizei th = (h + 63) & ~63;
    GLint old_act = 0x84C0, old_tex = 0, old_prog = 0;

    if (!rcs || rcs->drawpix_failed || !hilite_gl_ready() || !hgl.Uniform4f || !hgl.Uniform1f)
        return FALSE;
    if (rcs->drawpix_init_done && rcs->drawpix_w >= w && rcs->drawpix_h >= h)
        return TRUE;

    r_glGetIntegerv(0x84E0 /* GL_ACTIVE_TEXTURE */, &old_act);
    hgl.ActiveTexture(0x84C0 /* GL_TEXTURE0 */);
    r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
    r_glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &old_prog);
    while (r_glGetError() != GL_NO_ERROR) {}

    if (!rcs->drawpix_init_done)
    {
        static const char *vs150 =
            "#version 150 compatibility\n"
            "uniform vec4 uRect;\n"
            "uniform vec4 uUv;\n"
            "uniform float uZ;\n"
            "out vec2 vUv;\n"
            "void main() {\n"
            "  vec2 t = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
            "  vec2 p = vec2(mix(uRect.x, uRect.z, t.x), mix(uRect.y, uRect.w, t.y));\n"
            "  vUv = vec2(mix(uUv.x, uUv.z, t.x), mix(uUv.y, uUv.w, t.y));\n"
            "  gl_Position = vec4(p, uZ, 1.0);\n"
            "}\n";
        static const char *fs150 =
            "#version 150 compatibility\n"
            "uniform sampler2D uTex;\n"
            "in vec2 vUv;\n"
            "out vec4 outColor;\n"
            "void main() {\n"
            "  outColor = texture(uTex, vUv);\n"
            "}\n";
        static const char *vs330 =
            "#version 330 core\n"
            "uniform vec4 uRect;\n"
            "uniform vec4 uUv;\n"
            "uniform float uZ;\n"
            "out vec2 vUv;\n"
            "void main() {\n"
            "  vec2 t = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
            "  vec2 p = vec2(mix(uRect.x, uRect.z, t.x), mix(uRect.y, uRect.w, t.y));\n"
            "  vUv = vec2(mix(uUv.x, uUv.z, t.x), mix(uUv.y, uUv.w, t.y));\n"
            "  gl_Position = vec4(p, uZ, 1.0);\n"
            "}\n";
        static const char *fs330 =
            "#version 330 core\n"
            "uniform sampler2D uTex;\n"
            "in vec2 vUv;\n"
            "out vec4 outColor;\n"
            "void main() {\n"
            "  outColor = texture(uTex, vUv);\n"
            "}\n";
        GLint loc;

        rcs->drawpix_prog = hilite_compile_prog(vs150, fs150);
        if (!rcs->drawpix_prog) rcs->drawpix_prog = hilite_compile_prog(vs330, fs330);
        if (!rcs->drawpix_prog) goto fail;
        hgl.UseProgram(rcs->drawpix_prog);
        loc = hgl.GetUniformLocation(rcs->drawpix_prog, "uTex");
        if (loc >= 0) hgl.Uniform1i(loc, 0);
        rcs->drawpix_u_rect = hgl.GetUniformLocation(rcs->drawpix_prog, "uRect");
        rcs->drawpix_u_uv = hgl.GetUniformLocation(rcs->drawpix_prog, "uUv");
        rcs->drawpix_u_z = hgl.GetUniformLocation(rcs->drawpix_prog, "uZ");
        if (rcs->drawpix_u_rect < 0 || rcs->drawpix_u_uv < 0 || rcs->drawpix_u_z < 0)
            goto fail;

        hgl.GenVertexArrays(1, &rcs->drawpix_vao);
        hgl.GenTextures(1, &rcs->drawpix_tex);
        if (!rcs->drawpix_vao || !rcs->drawpix_tex)
            goto fail;

        r_glBindTexture(GL_TEXTURE_2D, rcs->drawpix_tex);
        hilite_setup_stencil_tex_params();
        r_glTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, tw, th, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        if (r_glGetError() != GL_NO_ERROR) goto fail;
        rcs->drawpix_w = tw;
        rcs->drawpix_h = th;
        rcs->drawpix_init_done = TRUE;
    }
    else
    {
        GLsizei nw = (tw > rcs->drawpix_w) ? tw : rcs->drawpix_w;
        GLsizei nh = (th > rcs->drawpix_h) ? th : rcs->drawpix_h;
        r_glBindTexture(GL_TEXTURE_2D, rcs->drawpix_tex);
        r_glTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, nw, nh, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
        if (r_glGetError() != GL_NO_ERROR) goto fail;
        rcs->drawpix_w = nw;
        rcs->drawpix_h = nh;
    }
    hgl.UseProgram((GLuint)old_prog);
    r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    hgl.ActiveTexture((GLenum)old_act);
    return TRUE;

fail:
    rcs->drawpix_failed = TRUE;
    TRACE("fast_drawpix unavailable on this context; falling back to glDrawPixels\n");
    if (rcs->drawpix_tex) { hgl.DeleteTextures(1, &rcs->drawpix_tex); rcs->drawpix_tex = 0; }
    if (rcs->drawpix_vao) { hgl.DeleteVertexArrays(1, &rcs->drawpix_vao); rcs->drawpix_vao = 0; }
    if (rcs->drawpix_prog) { hgl.DeleteProgram(rcs->drawpix_prog); rcs->drawpix_prog = 0; }
    rcs->drawpix_w = rcs->drawpix_h = 0;
    rcs->drawpix_init_done = FALSE;
    hgl.UseProgram((GLuint)old_prog);
    r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    hgl.ActiveTexture((GLenum)old_act);
    while (r_glGetError() != GL_NO_ERROR) {}
    return FALSE;
}

/* State that changes how a rectangle is drawn but that glDrawPixels ignores. */
static BOOL polygon_state_set(void)
{
    GLint mode[2] = { 0x1B02 /* GL_FILL */, 0x1B02 };
    int i;
    r_glGetIntegerv(0x0B40 /* GL_POLYGON_MODE */, mode);
    if (mode[0] != 0x1B02 || hgl.IsEnabled(0x0B42 /* GL_POLYGON_STIPPLE */)) return TRUE;
    for (i = 0; i < 6; i++)
        if (hgl.IsEnabled(0x3000 /* GL_CLIP_PLANE0 */ + i)) return TRUE;
    return FALSE;
}

static BOOL drawpixels_tex_fast(GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels)
{
    struct gl_scale_state *st;
    struct rc_state *rcs;
    GLint unpack_buf = 0, vp[4] = { 0 };
    GLint old_act = 0x84C0, old_tex = 0, old_prog = 0, old_vao = 0;
    GLboolean map_color = GL_FALSE, rp_valid = GL_FALSE, old_cull = GL_FALSE;
    GLfloat rpos[4] = { 0 }, dr[2] = { 0.0f, 1.0f }, zoom_x = 1.0f, zoom_y = 1.0f;
    float dz, ndc_z, nx0, ny0, nx1, ny1, u1, v1;

    if (!fast_drawpix || !is_wmgl || current_md() || !pixels || w <= 0 || h <= 0 || w > 8192 || h > 8192)
        return FALSE;
    if (type != GL_UNSIGNED_BYTE || (format != GL_BGRA && format != GL_BGR && format != GL_RGBA))
        return FALSE;
    st = cur_glstate();
    rcs = st ? st->rcs : NULL;
    if (!rcs || rcs->drawpix_failed)
        return FALSE;
    if (!hilite_gl_ready() || !hgl.Uniform4f || !hgl.Uniform1f)
        return FALSE;

    r_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING_, &unpack_buf);
    if (unpack_buf) return FALSE;
    if (hgl.IsEnabled(0x0BC0 /* GL_ALPHA_TEST */) || polygon_state_set()) return FALSE;
    hgl.GetBooleanv(0x0D10 /* GL_MAP_COLOR */, &map_color);
    if (map_color) return FALSE;

    hgl.GetBooleanv(0x0B08 /* GL_CURRENT_RASTER_POSITION_VALID */, &rp_valid);
    if (!rp_valid) return TRUE;

    r_glGetFloatv(0x0D16 /* GL_ZOOM_X */, &zoom_x);
    r_glGetFloatv(0x0D17 /* GL_ZOOM_Y */, &zoom_y);
    if (zoom_x == 0.0f || zoom_y == 0.0f) return TRUE;

    r_glGetIntegerv(0x0BA2 /* GL_VIEWPORT */, vp);
    if (vp[2] <= 0 || vp[3] <= 0) return FALSE;

    if (!drawpix_ensure_ready(rcs, w, h))
        return FALSE;

    r_glGetFloatv(0x0B07 /* GL_CURRENT_RASTER_POSITION */, rpos);
    r_glGetFloatv(0x0B70 /* GL_DEPTH_RANGE */, dr);
    dz = dr[1] - dr[0];
    if (dz < 0.0f) dz = -dz;
    if (dz <= 1e-7f)
        ndc_z = 0.0f;
    else
    {
        ndc_z = (2.0f * rpos[2] - (dr[0] + dr[1])) / (dr[1] - dr[0]);
        if (ndc_z < -1.0f) ndc_z = -1.0f;
        if (ndc_z > 1.0f) ndc_z = 1.0f;
    }

    nx0 = ((rpos[0] - (float)vp[0]) / (float)vp[2]) * 2.0f - 1.0f;
    ny0 = ((rpos[1] - (float)vp[1]) / (float)vp[3]) * 2.0f - 1.0f;
    nx1 = ((rpos[0] + (float)w * zoom_x - (float)vp[0]) / (float)vp[2]) * 2.0f - 1.0f;
    ny1 = ((rpos[1] + (float)h * zoom_y - (float)vp[1]) / (float)vp[3]) * 2.0f - 1.0f;
    u1 = (float)w / (float)rcs->drawpix_w;
    v1 = (float)h / (float)rcs->drawpix_h;

    r_glGetIntegerv(0x84E0 /* GL_ACTIVE_TEXTURE */, &old_act);
    hgl.ActiveTexture(0x84C0 /* GL_TEXTURE0 */);
    r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
    r_glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &old_prog);
    r_glGetIntegerv(0x85B5 /* GL_VERTEX_ARRAY_BINDING */, &old_vao);
    old_cull = hgl.IsEnabled(0x0B44 /* GL_CULL_FACE */);

    r_glBindTexture(GL_TEXTURE_2D, rcs->drawpix_tex);
    if (format == GL_BGR)
    {
        GLint align = 4, row_len = 0, skip_rows = 0, skip_px = 0;
        size_t need = (size_t)w * (size_t)h * 4;
        size_t row_px, src_stride;
        const BYTE *src_base;
        int dy;

        EnterCriticalSection(&bgr_lock);
        if (need > bgr_scratch_cap)
        {
            BYTE *nb = realloc(bgr_scratch, need);
            if (!nb)
            {
                LeaveCriticalSection(&bgr_lock);
                r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
                hgl.ActiveTexture((GLenum)old_act);
                return FALSE;
            }
            bgr_scratch = nb;
            bgr_scratch_cap = need;
        }
        r_glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
        r_glGetIntegerv(GL_UNPACK_ROW_LENGTH_, &row_len);
        r_glGetIntegerv(GL_UNPACK_SKIP_ROWS_, &skip_rows);
        r_glGetIntegerv(GL_UNPACK_SKIP_PIXELS_, &skip_px);
        row_px = (row_len > 0) ? (size_t)row_len : (size_t)w;
        src_stride = row_px * 3;
        if (align > 1) src_stride = (src_stride + (size_t)align - 1) & ~((size_t)align - 1);
        src_base = (const BYTE *)pixels + (size_t)skip_rows * src_stride + (size_t)skip_px * 3;
        for (dy = 0; dy < h; dy++)
            unpack_bgr_to_bgra_ssse3(src_base + (size_t)dy * src_stride,
                                     bgr_scratch + (size_t)dy * (size_t)w * 4, w);
        if (align != 4) r_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (row_len != 0) r_glPixelStorei(GL_UNPACK_ROW_LENGTH_, 0);
        if (skip_rows != 0) r_glPixelStorei(GL_UNPACK_SKIP_ROWS_, 0);
        if (skip_px != 0) r_glPixelStorei(GL_UNPACK_SKIP_PIXELS_, 0);
        r_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, bgr_scratch);
        if (align != 4) r_glPixelStorei(GL_UNPACK_ALIGNMENT, align);
        if (row_len != 0) r_glPixelStorei(GL_UNPACK_ROW_LENGTH_, row_len);
        if (skip_rows != 0) r_glPixelStorei(GL_UNPACK_SKIP_ROWS_, skip_rows);
        if (skip_px != 0) r_glPixelStorei(GL_UNPACK_SKIP_PIXELS_, skip_px);
        LeaveCriticalSection(&bgr_lock);
    }
    else
    {
        r_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, format, GL_UNSIGNED_BYTE, pixels);
    }

    if (old_cull) r_glDisable(0x0B44 /* GL_CULL_FACE */);
    hgl.UseProgram(rcs->drawpix_prog);
    hgl.BindVertexArray(rcs->drawpix_vao);
    hgl.Uniform4f(rcs->drawpix_u_rect, nx0, ny0, nx1, ny1);
    hgl.Uniform4f(rcs->drawpix_u_uv, 0.0f, 0.0f, u1, v1);
    hgl.Uniform1f(rcs->drawpix_u_z, ndc_z);
    r_glDrawArrays(0x0005 /* GL_TRIANGLE_STRIP */, 0, 4);

    if (old_cull) r_glEnable(0x0B44 /* GL_CULL_FACE */);
    hgl.BindVertexArray((GLuint)old_vao);
    hgl.UseProgram((GLuint)old_prog);
    r_glBindTexture(GL_TEXTURE_2D, (GLuint)old_tex);
    hgl.ActiveTexture((GLenum)old_act);
    if (perf || perf_ui) InterlockedIncrement(&perf_drawpix_fast);
    return TRUE;
}

void APIENTRY glDrawPixels(GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels)
{
    if (ui_trace.on) ui_trace_gl("glDrawPixels", __builtin_return_address(0));
    struct memdc *md = current_md();
    BOOL fast_ok = FALSE;
    if (md) memdc_mark_dirty(md);
    else rpix_mark_draw_dirty();
    depth_mark_dirty(FALSE, 0);
    fast_ok = drawpixels_tex_fast(w, h, format, type, pixels);
    if (!fast_ok && format == GL_BGR && type == GL_UNSIGNED_BYTE)
        fast_ok = drawpixels_bgr_fast(w, h, pixels);
    if (!debug)
    {
        if (!fast_ok) r_glDrawPixels(w, h, format, type, pixels);
        if (drawing_to_front())
        {
            if (front_flush) { r_glFlush(); front_dirty = FALSE; }
            else mark_front_dirty();
        }
        return;
    }
    counters[C_DRAWPIX]++;
    if (!fast_ok) r_glDrawPixels(w, h, format, type, pixels);
    after_front_op("glDrawPixels");
}

static const char *buffer_name(GLenum b)
{
    switch (b)
    {
    case 0x0404: return "FRONT";
    case 0x0405: return "BACK";
    case 0x0408: return "FRONT_AND_BACK";
    case 0: return "NONE";
    default: return b >= 0x8CE0 && b < 0x8D00 ? "COLOR_ATTACHMENT" : "other";
    }
}

static void wmgl_cancel_front_timer(void);
static void wmgl_flush_pending_front(void);

static BOOL lists_set_draw_buffer;   /* a display list contains glDrawBuffer */

/* Leaving GL_FRONT: show what was drawn into it (the wrapper does not see triangles, lines, etc. individually). */
static void leave_front_buffer(void)
{
    if (is_wmgl)
        wmgl_flush_pending_front();
    else if (front_flush_enabled())
    {
        r_glFlush();
        front_dirty = FALSE;
    }
}

/* The draw buffer changed in a way the wrapper did not see. */
static void resync_draw_buffer(void)
{
    struct gl_scale_state *st = cur_glstate();
    GLint db = 0;
    if (st && st->draw_fbo) return;   /* GL_DRAW_BUFFER is the framebuffer object's now */
    r_glGetIntegerv(GL_DRAW_BUFFER, &db);
    if (db) current_draw_buffer = (GLenum)db;
}

void APIENTRY glDrawBuffer(GLenum b)
{
    if (ui_trace.on) ui_trace_gl("glDrawBuffer", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    if (st && st->list_mode)
    {
        lists_set_draw_buffer = TRUE;
        if (st->list_mode == GL_COMPILE) { r_glDrawBuffer(b); return; }
    }
    if (st && st->draw_fbo) { r_glDrawBuffer(b); return; }   /* sets the framebuffer object's draw buffer */
    if (debug)
    {
        static unsigned n, front;
        if (b == 0x0404 || b == 0x0408) counters[C_DRAWBUF_FRONT]++;
        else if (b == 0x0405) counters[C_DRAWBUF_BACK]++;
        log_caller(b == 0x0404 || b == 0x0408 ? "glDrawBuffer(FRONT)" : "glDrawBuffer", __builtin_return_address(0));
        log_summary();
        if (b == 0x0404 || b == 0x0408) front++;
        if (++n <= 20 || n % 500 == 0 || ((b == 0x0404 || b == 0x0408) && front <= 20))
            TRACE("glDrawBuffer #%u: %s (%#x), FRONT count so far %u\n", n, buffer_name(b), b, front);
    }
    if (drawing_to_front() && b != 0x0404 && b != 0x0408) leave_front_buffer();
    r_glDrawBuffer(b);
    current_draw_buffer = b;
}

void APIENTRY glNewList(GLuint list, GLenum mode)
{
    if (ui_trace.on) ui_trace_gl("glNewList", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    if (mode == GL_COMPILE_AND_EXECUTE) window_depth_use(st, "a display list");
    r_glNewList(list, mode);
    if (st) st->list_mode = mode;
}

void APIENTRY glEndList(void)
{
    if (ui_trace.on) ui_trace_gl("glEndList", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    r_glEndList();
    if (st) st->list_mode = 0;
}

/* GL_COLOR_BUFFER_BIT saves and restores the draw buffer. */
void APIENTRY glPushAttrib(GLbitfield mask)
{
    if (ui_trace.on) ui_trace_gl("glPushAttrib", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;
    r_glPushAttrib(mask);
    if (!rcs || st->list_mode == GL_COMPILE) return;
    if (rcs->attrib_depth < RC_ATTRIB_DEPTH)
    {
        rcs->attribs[rcs->attrib_depth].mask = mask;
        rcs->attribs[rcs->attrib_depth].draw_buffer = current_draw_buffer;
        rcs->attribs[rcs->attrib_depth].read_buffer = rcs->read_buffer;
        rcs->attribs[rcs->attrib_depth].fbo = st->draw_fbo;
    }
    rcs->attrib_depth++;
}

void APIENTRY glPopAttrib(void)
{
    if (ui_trace.on) ui_trace_gl("glPopAttrib", __builtin_return_address(0));
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *rcs = st ? st->rcs : NULL;
    GLenum b;
    GLbitfield mask;
    int i;
    if (!rcs || st->list_mode == GL_COMPILE || rcs->attrib_depth <= 0) { r_glPopAttrib(); return; }
    i = --rcs->attrib_depth;
    if (i >= RC_ATTRIB_DEPTH)
    {
        rcs->state_valid = FALSE;
        rcs->depth_mask_known = FALSE;
        r_glPopAttrib();
        return;
    }
    mask = rcs->attribs[i].mask;
    if (mask & (0x00002000 /* GL_ENABLE_BIT */ | 0x00080000 /* GL_SCISSOR_BIT */ |
                0x00004000 /* GL_COLOR_BUFFER_BIT */ | 0x00000100 /* GL_DEPTH_BUFFER_BIT */ |
                0x00000400 /* GL_STENCIL_BUFFER_BIT */))
        rcs->state_valid = FALSE;
    if (mask & 0x00000100 /* GL_DEPTH_BUFFER_BIT */)
        rcs->depth_mask_known = FALSE;
    if ((mask & 0x00000020 /* GL_PIXEL_MODE_BIT */) && !st->read_fbo)
        rcs->read_buffer = rcs->attribs[i].read_buffer;
    if (!(mask & GL_COLOR_BUFFER_BIT) || st->draw_fbo)
    {
        r_glPopAttrib();
        return;
    }
    if (rcs->attribs[i].fbo) { r_glPopAttrib(); resync_draw_buffer(); return; }
    b = rcs->attribs[i].draw_buffer;
    if (drawing_to_front() && b != 0x0404 && b != 0x0408) leave_front_buffer();
    r_glPopAttrib();
    current_draw_buffer = b;
}

void APIENTRY glReadBuffer(GLenum b)
{
    if (ui_trace.on) ui_trace_gl("glReadBuffer", __builtin_return_address(0));
    static unsigned n;
    struct gl_scale_state *st = cur_glstate();
    if (st && st->rcs && !st->read_fbo && st->list_mode != GL_COMPILE)
        st->rcs->read_buffer = b;
    if (debug && (++n <= 20 || n % 500 == 0)) TRACE("glReadBuffer #%u: %s (%#x)\n", n, buffer_name(b), b);
    r_glReadBuffer(b);
}

/* ---- intercepted exports ---- */
int WINAPI wglChoosePixelFormat(HDC hdc, const PIXELFORMATDESCRIPTOR *ppfd)
{
    PIXELFORMATDESCRIPTOR pfd;
    int fmt;

    /* Pass window DCs unchanged to the backend (Solid Edge searches there itself via DescribePixelFormat). */
    if (!ppfd || !is_memdc(hdc)) return r_ChoosePixelFormat(hdc, ppfd);

    /* Backends may reject requests with nVersion != 1 (Solid Edge sends 0) and ignore Accum; therefore
     * select ourselves among the formats reported as bitmap-capable (single-buffered). */
    pfd = *ppfd;
    fmt = choose_memdc_format(hdc, &pfd);
    if (fmt <= 0)
    {
        to_window_pfd(&pfd);
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.iPixelType = PFD_TYPE_RGBA;
        fmt = r_ChoosePixelFormat(hdc, &pfd);
    }
    if (fmt <= 0) fmt = default_format(hdc);   /* for memory DCs never return 0: next best format */
    TRACE("ChoosePixelFormat(memory DC %p, flags %#lx, color %u, depth %u, stencil %u) -> %d\n", hdc,
          (unsigned long)ppfd->dwFlags, ppfd->cColorBits, ppfd->cDepthBits, ppfd->cStencilBits, fmt);
    return fmt;
}

int WINAPI wglDescribePixelFormat(HDC hdc, int fmt, UINT size, PIXELFORMATDESCRIPTOR *pfd)
{
    int ret = r_DescribePixelFormat(hdc, fmt, size, pfd);
    /* For memory DCs: advertise single-buffered window formats as bitmap-capable so the application's
     * own format search (which reads DescribePixelFormat directly) succeeds. */
    if (ret && pfd && size >= sizeof(*pfd) && is_memdc(hdc) &&
        (pfd->dwFlags & PFD_DRAW_TO_WINDOW) && !(pfd->dwFlags & PFD_DOUBLEBUFFER))
        pfd->dwFlags |= BITMAP_FLAGS;
    return ret;
}

int WINAPI wglGetPixelFormat(HDC hdc)
{
    struct memdc *md;
    if (is_memdc(hdc) && (md = find_memdc(hdc, FALSE)) && md->fmt > 0) return md->fmt;
    return r_GetPixelFormat(hdc);
}

BOOL WINAPI wglSetPixelFormat(HDC hdc, int fmt, const PIXELFORMATDESCRIPTOR *pfd)
{
    struct memdc *md;

    if (!is_memdc(hdc)) return r_SetPixelFormat(hdc, fmt, pfd);
    if (fmt <= 0) return FALSE;
    if (!(md = find_memdc(hdc, TRUE))) return FALSE;
    if (md->fmt > 0 && md->fmt != fmt) return FALSE;   /* as on Windows: only once */
    md->fmt = fmt;
    TRACE("SetPixelFormat(memory DC %p, %d)\n", hdc, fmt);
    return TRUE;
}

static HGLRC create_on_memdc(HDC hdc, HGLRC share, const int *attribs)
{
    struct memdc *md = find_memdc(hdc, TRUE);
    HGLRC rc;

    if (!md || !ensure_helper(md)) return NULL;
    if (attribs && r_CreateContextAttribsARB)
    {
        rc = r_CreateContextAttribsARB(md->wdc, share, attribs);
        if (share) TRACE("CreateContextAttribsARB(memory DC %p, share %p) -> %p\n", hdc, share, rc);
    }
    else
        rc = r_CreateContext(md->wdc);
    if (rc) add_ctx(rc, md);
    TRACE("Context %p on memory DC %p (helper window %p)\n", rc, hdc, md->wnd);
    return rc;
}

HGLRC WINAPI wglCreateContext(HDC hdc)
{
    setup_backend_hooks();
    if (!is_memdc(hdc))
    {
        HGLRC rc = r_CreateContext(hdc);
        if (!rc) TRACE("wglCreateContext(window DC %p, format %d) failed\n", hdc, r_GetPixelFormat(hdc));
        return rc;
    }
    return create_on_memdc(hdc, NULL, NULL);
}

static HGLRC WINAPI my_CreateContextAttribsARB(HDC hdc, HGLRC share, const int *attribs)
{
    setup_backend_hooks();
    if (!is_memdc(hdc))
    {
        HGLRC rc = r_CreateContextAttribsARB(hdc, share, attribs);
        if (!rc || share) TRACE("CreateContextAttribsARB(window DC %p, share %p) -> %p\n", hdc, share, rc);
        return rc;
    }
    return create_on_memdc(hdc, share, attribs);
}

/* Trace (a), HUD condition: view.dvx 0x19b64 fetches the HUD controller only when Visual!JGetBufferRegionLevel(features) > 1.
 * MEMDC_GL_HUD_BRL=log   replaces the function with an equivalent implementation that logs argument, result, and
 *                        caller (Visual 0x44c680: level 2 if bit 16 and ENABLE_BUFFER_REGIONS,
 *                        else 1+bit 10 if (f & 0x10010000) == 0x10000, else 0).
 * MEMDC_GL_HUD_BRL=force like log, but returns at least 2 for calls from view.dvx (return RVA 0x19b6a). */
static int hud_brl_modus;   /* 0 off, 1 log, 2 force */
static volatile DWORD brl_renderer_flags;   /* last passed by render.dll to JGetBufferRegionLevel (with bit 16) */
static DWORD (*r_JGetDebugBOOL)(const char *, int);

static int WINAPI ersatz_JGetBufferRegionLevel(DWORD f)
{
    void *ret = __builtin_return_address(0);
    HMODULE mod = NULL;
    char path[MAX_PATH] = "?", *name;
    DWORD rva = 0;
    int stufe, aus_view = 0;
    static unsigned n;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)ret, &mod) && mod)
    {
        rva = (DWORD)((char *)ret - (char *)mod);
        GetModuleFileNameA(mod, path, sizeof(path));
    }
    name = strrchr(path, '\\');
    name = name ? name + 1 : path;
    if (r_JGetDebugBOOL && r_JGetDebugBOOL("ENABLE_BUFFER_REGIONS", 1) && (f & 0x10000)) stufe = 2;
    else if ((f & 0x10010000) == 0x10000) stufe = 1 + ((f >> 10) & 1);
    else stufe = 0;
    aus_view = !_stricmp(name, "view.dvx") && rva == 0x19b6a;
    if (!_stricmp(name, "render.dll") && (f & 0x10000)) brl_renderer_flags = f;
    if (aus_view || ++n <= 40 || n % 500 == 0)
        if (debug) fprintf(stderr, "memdc_gl: [%lu] JGetBufferRegionLevel(%#lx) = %d, caller %s+%#lx%s\n",
                (unsigned long)GetTickCount(), (unsigned long)f, stufe, name, (unsigned long)rva,
                aus_view ? (hud_brl_modus == 2 && stufe < 2 ? " -> HUD condition, forced 2" : " -> HUD condition") : "");
    if (aus_view && hud_brl_modus == 2 && stufe < 2) stufe = 2;
    return stufe;
}

static BOOL setup_hud_hooks(void)
{
    static int done;
    HMODULE visual;
    unsigned char *ziel, code[12];
    DWORD alt;
    const char *e;
    if (done) return TRUE;
    e = getenv("MEMDC_GL_HUD_BRL");
    if (!e || !*e || *e == '0') { done = 1; return TRUE; }
    visual = GetModuleHandleA("Visual.dll");
    if (!visual) return FALSE;   /* retry later */
    done = 1;
    hud_brl_modus = !strcmp(e, "force") ? 2 : 1;
    r_JGetDebugBOOL = (void *)GetProcAddress(visual, "?JGetDebugBOOL@@YAKPEBDH@Z");
    ziel = (unsigned char *)GetProcAddress(visual, "?JGetBufferRegionLevel@@YAHK@Z");
    if (!ziel) { if (debug) fprintf(stderr, "memdc_gl: JGetBufferRegionLevel not found\n"); return TRUE; }
    code[0] = 0x48; code[1] = 0xB8;                     /* mov rax, imm64 */
    *(void **)(code + 2) = (void *)ersatz_JGetBufferRegionLevel;
    code[10] = 0xFF; code[11] = 0xE0;                   /* jmp rax */
    if (!VirtualProtect(ziel, sizeof(code), PAGE_EXECUTE_READWRITE, &alt)) return TRUE;
    memcpy(ziel, code, sizeof(code));
    VirtualProtect(ziel, sizeof(code), alt, &alt);
    FlushInstructionCache(GetCurrentProcess(), ziel, sizeof(code));
    if (debug) fprintf(stderr, "memdc_gl: HUD condition: Visual!JGetBufferRegionLevel %p replaced (mode %s)\n", ziel,
            hud_brl_modus == 2 ? "force" : "log");
    return TRUE;
}


/* Trace (a), case 3: log JView fields. view.dvx JView vtable (RVA 0x5ee18) slot 16 (+0x80) = 0x19740 is the
 * function with the HUD check (0x19b0b). MEMDC_GL_HUD_VIEW=1 replaces the vtable entry with a stub that reads
 * the fields before the original: +0x90 (view), +0x1d8, +0x4d8, +0x498 (HRESULT), +0x4d0 (controller), +0x48c
 * (features), +0x490 (attach cookie), +0x630 (Show), plus the view type from (+0x90)->vtable+0x48. */
void *jview_orig_80;
void jview_80_stub(void);
__asm__(".globl jview_80_stub\n"
        "jview_80_stub:\n"
        "  push %rcx\n  push %rdx\n  push %r8\n  push %r9\n"
        "  sub $0x28, %rsp\n"
        "  call log_jview_fields\n"
        "  add $0x28, %rsp\n"
        "  pop %r9\n  pop %r8\n  pop %rdx\n  pop %rcx\n"
        "  jmp *jview_orig_80(%rip)\n");

static int jview_fix;
static char *view_basis;   /* view.dvx */
typedef void *(*fn_b7e0)(void *, int);   /* view.dvx 0xb7e0: views table; 0 = lookup, 1 = register, -1 = unregister */

/* Second table, view.dvx 0xb4a0: same modes, but holds the IJView interface of each JView (this + 0x30). A nested view
 * (type 4: a sketch) hands its mouse messages to its parent view, which it finds only through this table
 * (view 0x19d72). Without the parent's entry the view cube gets no input in a sketch. */
#define JVIEW_IJVIEW 0x30

/* Timeline (MEMDC_GL_TRACE_UI): one line per JView when its type or its parent's table entry changes. */
static void trace_jview(char *jv)
{
    static struct { char *jv; long kind; void *parent, *found; } seen[16];
    static int next;
    typedef long (*fn48)(void *, long *, void **);
    typedef void *(*fn60)(void *);
    void **view_obj = *(void ***)(jv + 0x90), *unk = NULL, *parent, *found = NULL;
    long kind = -1;
    int i;
    if (!view_obj || ((fn48)((void **)*view_obj)[0x48 / 8])(view_obj, &kind, &unk) < 0) return;
    if (unk) ((unsigned long (*)(void *))((void **)*(void **)unk)[2])(unk);
    parent = ((fn60)((void **)*view_obj)[0x60 / 8])(view_obj);   /* as in view 0x19a3c; not addref'ed */
    if (parent) found = ((fn_b7e0)(view_basis + 0xb4a0))(parent, 0);
    for (i = 0; i < 16 && seen[i].jv != jv; i++) ;
    if (i < 16 && seen[i].kind == kind && seen[i].parent == parent && seen[i].found == found) return;
    if (i == 16) { i = next; next = (next + 1) % 16; }
    seen[i].jv = jv; seen[i].kind = kind; seen[i].parent = parent; seen[i].found = found;
    ui_trace_line();
    ui_trace_text("view %p type %ld%s, input goes to %p, %s\n", (void *)(jv + JVIEW_IJVIEW), kind,
                  kind == 4 ? " (nested)" : "", parent, found ? "which is registered" : "which is NOT registered");
}

void log_jview_fields(char *jv)
{
    static char *ready_jvs[16];
    static int n_ready_jvs;
    static char last_tick[160];
    static unsigned n, fix_meldungen;
    char line[160];
    int i;
    if (ui_trace_here()) trace_jview(jv);
    if (!debug && *(unsigned *)(jv + 0x48c))
    {
        for (i = 0; i < n_ready_jvs; i++)
            if (ready_jvs[i] == jv) return;
    }
    void *registered = ((fn_b7e0)(view_basis + 0xb7e0))(jv, 0);   /* same call as view 0x1982c */
    if (!registered && jview_fix)
    {
        /* Register as in the JView constructor (view 0xfb5b: 0xb7e0(this, 1)); failed there due to the
         * Wine LockCount check (see setup_jview_hook). */
        void *r = ((fn_b7e0)(view_basis + 0xb7e0))(jv, 1);
        void *neu = ((fn_b7e0)(view_basis + 0xb7e0))(jv, 0);
        if (debug) fprintf(stderr, "memdc_gl: [%lu] fix: JView %p registered retroactively (insert -> %p, lookup -> %p)\n",
                (unsigned long)GetTickCount(), jv, r, neu);
        registered = neu;
    }
    if (jview_fix && !((fn_b7e0)(view_basis + 0xb4a0))(jv + JVIEW_IJVIEW, 0))
    {
        /* Same for the second table (constructor: view 0xfb69; the destructor removes the entry at 0x14bd1). */
        void *neu = ((fn_b7e0)(view_basis + 0xb4a0))(jv + JVIEW_IJVIEW, 1);
        if (debug) fprintf(stderr, "memdc_gl: [%lu] fix: IJView of JView %p registered retroactively (insert -> %p)\n",
                (unsigned long)GetTickCount(), jv, neu);
        if (ui_trace_here())
        {
            ui_trace_line();
            ui_trace_text("view %p was missing from the table of parent views, added\n", (void *)(jv + JVIEW_IJVIEW));
        }
    }
    if (jview_fix && *(void **)(jv + 0x90) && !*(unsigned *)(jv + 0x48c))
    {
        /* as in view 0x198f8–0x19915: (+0xe8)->vtable+0x30(&+0x48c) = JCoreView::IJRenderSetupImp::GetSupportedFeatures */
        void **setup = *(void ***)(jv + 0xe8);
        long hr = -1;
        unsigned val = 0;
        if (setup)
        {
            typedef long (*fn30)(void *, unsigned *);
            hr = ((fn30)((void **)*setup)[0x30 / 8])(setup, &val);
        }
        if (++fix_meldungen <= 10)
            if (debug) fprintf(stderr, "memdc_gl: [%lu] fix: GetSupportedFeatures(+e8=%p) -> hr %#lx, features %#x; render.dll reports %#lx\n",
                    (unsigned long)GetTickCount(), (void *)setup, (unsigned long)hr, val,
                    (unsigned long)brl_renderer_flags);
        if (hr >= 0 && val) *(unsigned *)(jv + 0x48c) = val;
        else if (brl_renderer_flags)
        {
            *(unsigned *)(jv + 0x48c) = brl_renderer_flags;
            if (fix_meldungen <= 10)
                if (debug) fprintf(stderr, "memdc_gl: fix: JView %p +0x48c <- %#lx (renderer features)\n", jv,
                        (unsigned long)brl_renderer_flags);
        }
    }
    if (registered && (!*(void **)(jv + 0x90) || *(unsigned *)(jv + 0x48c)))
    {
        for (i = 0; i < n_ready_jvs; i++) if (ready_jvs[i] == jv) break;
        if (i == n_ready_jvs && n_ready_jvs < 16) ready_jvs[n_ready_jvs++] = jv;
    }
    void **view_obj = *(void ***)(jv + 0x90);
    long kind = -1;
    if (!debug) return;
    if (view_obj)
    {
        /* as in view 0x19929–0x19956: (+0x90)->vtable+0x48(&kind, &unk) */
        void *unk = NULL;
        typedef long (*fn48)(void *, long *, void **);
        long hr = ((fn48)((void **)*view_obj)[0x48 / 8])(view_obj, &kind, &unk);
        if (unk) ((unsigned long (*)(void *))((void **)*(void **)unk)[2])(unk);
        if (hr < 0) kind = -2;
    }
    snprintf(line, sizeof(line), "b7e0=%p +90=%p type=%ld +1d8=%u +4d8=%u +498=%#x +4d0=%p +48c=%#x +490=%p show=%u",
             registered, (void *)view_obj, kind, *(unsigned *)(jv + 0x1d8), *(unsigned *)(jv + 0x4d8), *(unsigned *)(jv + 0x498),
             *(void **)(jv + 0x4d0), *(unsigned *)(jv + 0x48c), *(void **)(jv + 0x490), *(unsigned *)(jv + 0x630));
    n++;
    if (strcmp(line, last_tick) || n % 200 == 0)
    {
        strcpy(last_tick, line);
        if (debug) fprintf(stderr, "memdc_gl: [%lu] JView %p vfunc+0x80 #%u: %s\n", (unsigned long)GetTickCount(), jv, n, line);
    }
}

static BOOL setup_jview_hook(void)
{
    static int done;
    const char *e;
    HMODULE view;
    void **slot;
    DWORD alt;
    if (done) return TRUE;
    e = getenv("MEMDC_GL_HUD_VIEW");
    if (!e || !*e || *e == '0') { done = 1; return TRUE; }
    view = GetModuleHandleA("view.dvx");
    if (!view) return FALSE;   /* view.dvx is only loaded with the document; retry on next wglMakeCurrent */
    done = 1;
    view_basis = (char *)view;
    jview_fix = !strcmp(e, "fix");
    if (jview_fix)
    {
        /* Cause: after EnterCriticalSection(&lock+8), view.dvx checks lock+0x10 = CRITICAL_SECTION.LockCount
         * != 0 (0xb50c, 0xb84c). Windows since Vista: held lock -> LockCount = -2 (!= 0). Wine (NT4 semantics):
         * held lock -> LockCount = 0 -> 0xb7e0 always returns NULL, JView is never registered/found.
         * Fix: replace the conditional jump (je, 6 bytes) at both sites with NOPs = Windows behavior. */
        static const unsigned stellen[2] = { 0xb510, 0xb850 };
        static const unsigned char erwartet[2][6] = { { 0x0f, 0x84, 0x3b, 0x01, 0x00, 0x00 },
                                                      { 0x0f, 0x84, 0x3b, 0x01, 0x00, 0x00 } };
        int k;
        for (k = 0; k < 2; k++)
        {
            unsigned char *ziel = (unsigned char *)view + stellen[k];
            DWORD alt2;
            if (memcmp(ziel - 4, "\x83\x78\x10\x00", 4) || memcmp(ziel, erwartet[k], 6))
            {
                fprintf(stderr, "memdc_gl: fix: view.dvx+%#x does not match, left unchanged\n", stellen[k]);
                continue;
            }
            if (!VirtualProtect(ziel, 6, PAGE_EXECUTE_READWRITE, &alt2)) continue;
            memcpy(ziel, "\x66\x0f\x1f\x44\x00\x00", 6);   /* 6-byte NOP */
            VirtualProtect(ziel, 6, alt2, &alt2);
            FlushInstructionCache(GetCurrentProcess(), ziel, 6);
            if (debug) fprintf(stderr, "memdc_gl: fix: view.dvx+%#x LockCount check removed\n", stellen[k]);
        }
    }
    slot = (void **)((char *)view + 0x5ee18 + 0x80);
    if ((char *)*slot != (char *)view + 0x19740)
    {
        fprintf(stderr, "memdc_gl: JView vtable does not match (%p), no hook installed\n", *slot);
        return TRUE;
    }
    jview_orig_80 = *slot;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &alt)) return TRUE;
    *slot = (void *)jview_80_stub;
    VirtualProtect(slot, sizeof(void *), alt, &alt);
    if (debug) fprintf(stderr, "memdc_gl: JView vfunc+0x80 (view.dvx+0x19740) logging enabled%s\n",
            jview_fix ? ", +0x48c will be backfilled when 0 (fix)" : "");
    return TRUE;
}

/* "Close sketch" (MEMDC_GL_OLEMENU=fix, see docs/close-sketch.md): The sketch/profile environment is an
 * in-place active OLE object. When exiting, jengine calls IOleInPlaceFrame::SetMenu(NULL, ...) twice (first
 * JInPlaceObject::UIDeactivate itself, then via OLESITE IOleInPlaceSite::OnUIDeactivate); both end up in
 * ole32!OleSetMenuDescriptor(NULL, hwndFrame, ...). Wine's version returns E_FAIL if no menu hook is (still)
 * installed for the thread (OLEMenu_UnInstallHooks), so the second call fails. Windows reports no error here.
 * OnUIDeactivate propagates E_FAIL, HProfiles::_EndSketch aborts, and the environment remains active.
 * Fix: redirect jengine.dll's import entry to a wrapper that turns E_FAIL into S_OK when removing (hOleMenu == NULL).
 * jengine is the only Solid Edge module that imports OleSetMenuDescriptor. */
typedef HRESULT (WINAPI *osmd_fn)(HANDLE, HWND, HWND, void *, void *);
static osmd_fn osmd_orig;

static HRESULT WINAPI osmd_stub(HANDLE olemenu, HWND frame, HWND aktiv, void *ipframe, void *ipobj)
{
    HRESULT hr;
    /* the hooks this installs would slow down every window message for as long as the sketch is open: see ui_ole.h */
    if (olemenu) ui_ole_begin(frame);
    hr = osmd_orig(olemenu, frame, aktiv, ipframe, ipobj);
    if (olemenu) ui_ole_end();
    if (!olemenu && hr == E_FAIL)
    {
        if (debug) fprintf(stderr, "memdc_gl: OleSetMenuDescriptor(NULL, %p): E_FAIL -> S_OK (no menu hook left)\n", frame);
        hr = S_OK;
    }
    return hr;
}

static BOOL setup_olemenu_fix(void)
{
    static int done;
    const char *e;
    BYTE *b;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (done) return TRUE;
    e = getenv("MEMDC_GL_OLEMENU");
    if (!e || !*e || *e == '0') { done = 1; return TRUE; }
    b = (BYTE *)GetModuleHandleA("jengine.dll");
    if (!b) return FALSE;   /* not loaded yet: retry on next wglMakeCurrent */
    done = 1;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); dd->VirtualAddress && imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), "ole32.dll")) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name, "OleSetMenuDescriptor")) continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) return TRUE;
            osmd_orig = (osmd_fn)iat->u1.Function;
            iat->u1.Function = (ULONG_PTR)osmd_stub;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            if (debug) fprintf(stderr, "memdc_gl: redirected OleSetMenuDescriptor import of jengine.dll (fix)\n");
            return TRUE;
        }
    }
    fprintf(stderr, "memdc_gl: jengine.dll does not import OleSetMenuDescriptor, no hook installed\n");
    return TRUE;
}

static HANDLE WINAPI se_FindFirstPrinterChangeNotification(HANDLE hPrinter, DWORD fdwFilter,
                                                           DWORD fdwOptions, LPVOID pPrinterNotifyOptions)
{
    (void)hPrinter; (void)fdwFilter; (void)fdwOptions; (void)pPrinterNotifyOptions;
    return CreateEventW(NULL, TRUE, TRUE, NULL);
}

static BOOL WINAPI se_FindClosePrinterChangeNotification(HANDLE hChange)
{
    return (hChange && hChange != INVALID_HANDLE_VALUE) ? CloseHandle(hChange) : FALSE;
}

static HDC (WINAPI *r_CreateDCW)(LPCWSTR, LPCWSTR, LPCWSTR, const DEVMODEW *);
static int (WINAPI *r_StartDocW)(HDC, const DOCINFOW *);
static int (WINAPI *r_EndDoc)(HDC);

#define MAX_SE_PS_JOBS 8
struct se_ps_job
{
    HDC hdc;
    int w_pt;
    int h_pt;
    WCHAR path[MAX_PATH];
};
static struct se_ps_job se_ps_jobs[MAX_SE_PS_JOBS];
static int se_ps_job_next;

static HDC WINAPI se_CreateDCW(LPCWSTR pwszDriver, LPCWSTR pwszDevice, LPCWSTR pszPort, const DEVMODEW *pdm)
{
    HDC hdc = (r_CreateDCW ? r_CreateDCW : CreateDCW)(pwszDriver, pwszDevice, pszPort, pdm);
    if (hdc && pdm && pdm->dmPaperWidth > 0 && pdm->dmPaperLength > 0)
    {
        int w_pt = (int)((double)pdm->dmPaperWidth * 72.0 / 254.0 + 0.5);
        int h_pt = (int)((double)pdm->dmPaperLength * 72.0 / 254.0 + 0.5);
        if (w_pt > 0 && h_pt > 0)
        {
            int i, slot = -1;
            EnterCriticalSection(&lock);
            for (i = 0; i < MAX_SE_PS_JOBS; i++)
            {
                if (se_ps_jobs[i].hdc == hdc) { slot = i; break; }
                if (slot < 0 && !se_ps_jobs[i].hdc) slot = i;
            }
            if (slot < 0)
            {
                slot = se_ps_job_next;
                se_ps_job_next = (se_ps_job_next + 1) & (MAX_SE_PS_JOBS - 1);
            }
            se_ps_jobs[slot].hdc = hdc;
            se_ps_jobs[slot].w_pt = w_pt;
            se_ps_jobs[slot].h_pt = h_pt;
            se_ps_jobs[slot].path[0] = 0;
            LeaveCriticalSection(&lock);
        }
    }
    return hdc;
}

static int WINAPI se_StartDocW(HDC hdc, const DOCINFOW *lpdi)
{
    if (hdc && lpdi && lpdi->lpszOutput && lpdi->lpszOutput[0])
    {
        int i;
        EnterCriticalSection(&lock);
        for (i = 0; i < MAX_SE_PS_JOBS; i++)
        {
            if (se_ps_jobs[i].hdc == hdc)
            {
                wcsncpy(se_ps_jobs[i].path, lpdi->lpszOutput, MAX_PATH - 1);
                se_ps_jobs[i].path[MAX_PATH - 1] = 0;
                break;
            }
        }
        LeaveCriticalSection(&lock);
    }
    return (r_StartDocW ? r_StartDocW : StartDocW)(hdc, lpdi);
}

static void inject_ps_pagesize(const WCHAR *path, int w_pt, int h_pt)
{
    HANDLE hf;
    DWORD sz, rd = 0, wr = 0;
    char *buf, *pos, cmd[128];
    size_t scan_len, cmd_len, prefix_len, tail_len;

    hf = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    sz = GetFileSize(hf, NULL);
    if (sz == INVALID_FILE_SIZE || sz < 32 || sz > 64u * 1024u * 1024u)
    {
        CloseHandle(hf);
        return;
    }
    buf = malloc((size_t)sz + 1);
    if (!buf)
    {
        CloseHandle(hf);
        return;
    }
    if (!ReadFile(hf, buf, sz, &rd, NULL) || rd == 0)
    {
        free(buf);
        CloseHandle(hf);
        return;
    }
    CloseHandle(hf);
    buf[rd] = 0;

    scan_len = rd < 65536u ? (size_t)rd : 65536u;
    pos = NULL;
    for (size_t k = 0; k + 10 <= scan_len; k++)
    {
        if (memcmp(buf + k, "\n%%EndSetup", 10) == 0)
        {
            pos = buf + k;
            break;
        }
    }
    if (!pos)
    {
        free(buf);
        return;
    }

    snprintf(cmd, sizeof(cmd), "\n<</PageSize[%d %d]/ImagingBBox null>>setpagedevice", w_pt, h_pt);
    cmd_len = strlen(cmd);
    prefix_len = (size_t)(pos - buf);
    tail_len = (size_t)rd - prefix_len;

    hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE)
    {
        WriteFile(hf, buf, (DWORD)prefix_len, &wr, NULL);
        WriteFile(hf, cmd, (DWORD)cmd_len, &wr, NULL);
        WriteFile(hf, pos, (DWORD)tail_len, &wr, NULL);
        CloseHandle(hf);
        TRACE("injected PS PageSize [%d %d]\n", w_pt, h_pt);
    }
    free(buf);
}

static int WINAPI se_EndDoc(HDC hdc)
{
    int ret = (r_EndDoc ? r_EndDoc : EndDoc)(hdc);
    int w_pt = 0, h_pt = 0, i;
    WCHAR path[MAX_PATH];
    path[0] = 0;
    if (hdc)
    {
        EnterCriticalSection(&lock);
        for (i = 0; i < MAX_SE_PS_JOBS; i++)
        {
            if (se_ps_jobs[i].hdc == hdc)
            {
                w_pt = se_ps_jobs[i].w_pt;
                h_pt = se_ps_jobs[i].h_pt;
                wcsncpy(path, se_ps_jobs[i].path, MAX_PATH - 1);
                path[MAX_PATH - 1] = 0;
                se_ps_jobs[i].hdc = NULL;
                break;
            }
        }
        LeaveCriticalSection(&lock);
    }
    if (ret > 0 && w_pt > 0 && h_pt > 0 && path[0])
        inject_ps_pagesize(path, w_pt, h_pt);
    return ret;
}

static void patch_trnsup_module(HMODULE mod)
{
    static HMODULE patched_trnsup;
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;
    if (!mod || mod == patched_trnsup) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        const char *dll = (const char *)(b + imp->Name);
        int is_spool = !_stricmp(dll, "winspool.drv");
        int is_gdi = !_stricmp(dll, "gdi32.dll");
        IMAGE_THUNK_DATA *name, *iat;
        if (!is_spool && !is_gdi) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            void *rep = NULL;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (is_spool)
            {
                if (!strcmp(fn, "FindFirstPrinterChangeNotification"))
                    rep = (void *)se_FindFirstPrinterChangeNotification;
                else if (!strcmp(fn, "FindClosePrinterChangeNotification"))
                    rep = (void *)se_FindClosePrinterChangeNotification;
            }
            else if (is_gdi)
            {
                if (!strcmp(fn, "CreateDCW"))
                {
                    if (!r_CreateDCW) r_CreateDCW = (void *)iat->u1.Function;
                    rep = (void *)se_CreateDCW;
                }
                else if (!strcmp(fn, "StartDocW"))
                {
                    if (!r_StartDocW) r_StartDocW = (void *)iat->u1.Function;
                    rep = (void *)se_StartDocW;
                }
                else if (!strcmp(fn, "EndDoc"))
                {
                    if (!r_EndDoc) r_EndDoc = (void *)iat->u1.Function;
                    rep = (void *)se_EndDoc;
                }
            }
            if (!rep) continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)rep;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_any = TRUE;
        }
    }
    if (patched_any)
    {
        patched_trnsup = mod;
        TRACE("patched TRNSUP.dll printer notifications & PS PageSize (%p)\n", (void *)mod);
    }
}

typedef struct _SE_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} SE_UNICODE_STRING;

typedef struct _SE_LDR_DLL_LOADED_NOTIFICATION_DATA {
    ULONG Flags;
    const SE_UNICODE_STRING *FullDllName;
    const SE_UNICODE_STRING *BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
} SE_LDR_DLL_LOADED_NOTIFICATION_DATA;

typedef union _SE_LDR_DLL_NOTIFICATION_DATA {
    SE_LDR_DLL_LOADED_NOTIFICATION_DATA Loaded;
} SE_LDR_DLL_NOTIFICATION_DATA;

typedef void (CALLBACK *SE_PLDR_DLL_NOTIFICATION_FUNCTION)(ULONG Reason, const SE_LDR_DLL_NOTIFICATION_DATA *Data, PVOID Context);
typedef LONG (NTAPI *SE_LdrRegisterDllNotification_fn)(ULONG Flags, SE_PLDR_DLL_NOTIFICATION_FUNCTION Fn, PVOID Ctx, PVOID *Cookie);
typedef LONG (NTAPI *SE_LdrUnregisterDllNotification_fn)(PVOID Cookie);
static BOOL (WINAPI *r_StrokePath)(HDC);

static BOOL WINAPI se_StrokePath(HDC hdc)
{
    BOOL ok = r_StrokePath ? r_StrokePath(hdc) : StrokePath(hdc);
    if (!ok && hdc && GetDeviceCaps(hdc, TECHNOLOGY) == DT_RASPRINTER)
    {
        AbortPath(hdc);
        return TRUE;
    }
    return ok;
}

static void patch_sheetvw_module(HMODULE mod)
{
    static HMODULE patched_sheetvw;
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (!mod || mod == patched_sheetvw) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), "gdi32.dll")) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (strcmp(fn, "StrokePath")) continue;
            if (!r_StrokePath) r_StrokePath = (void *)iat->u1.Function;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)se_StrokePath;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_sheetvw = mod;
            TRACE("patched sheetvw.dvx StrokePath (%p)\n", (void *)mod);
            return;
        }
    }
}

static PVOID trnsup_dll_cookie;

static void WINAPI se_HRerrEx(const char *a1, int a2, HRESULT hr, const char *msg,
                              const char *file, int line, const char *func)
{
    (void)a1; (void)a2;
    if (debug)
        TRACE("HRerrEx: hr=0x%08lx %s:%d (%s)%s%s\n",
              (unsigned long)(DWORD)hr, file ? file : "?", line,
              func ? func : "?", msg ? " " : "", msg ? msg : "");
}

static void patch_jutil_hrerr(HMODULE mod)
{
    static HMODULE patched_jutil;
    BYTE *p;
    DWORD alt;
    ULONG_PTR dst;
    if (!debug || !mod || mod == patched_jutil) return;
    p = (BYTE *)GetProcAddress(mod, "HRerrEx");
    if (!p) return;
    if (p[0] == 0xc2 && p[1] == 0x00 && p[2] == 0x00 && p[3] == 0xcc && p[11] == 0xcc)
    {
        if (VirtualProtect(p, 12, PAGE_EXECUTE_READWRITE, &alt))
        {
            dst = (ULONG_PTR)se_HRerrEx;
            p[0] = 0x48; p[1] = 0xb8;
            memcpy(p + 2, &dst, sizeof(dst));
            p[10] = 0xff; p[11] = 0xe0;
            VirtualProtect(p, 12, alt, &alt);
            FlushInstructionCache(GetCurrentProcess(), p, 12);
            patched_jutil = mod;
            TRACE("patched JUtil.dll!HRerrEx (%p)\n", (void *)p);
        }
    }
}

static HMODULE patched_ck_mods[256];

static BOOL is_system_dll_name(const wchar_t *name, USHORT byte_len)
{
    static const wchar_t *const skip[] = {
        L"ntdll.dll", L"kernel32.dll", L"kernelbase.dll", L"user32.dll", L"gdi32.dll",
        L"win32u.dll", L"advapi32.dll", L"ucrtbase.dll", L"msvcrt.dll", L"opengl32.dll",
        L"wmgl_opengl32.dll", L"winemetalgl.dll", L"d3d11.dll", L"d3d10core.dll", L"dxgi.dll",
        L"d2d1.dll", L"winemac.drv"
    };
    size_t len = byte_len / sizeof(wchar_t);
    int i;
    if (!name || !len) return TRUE;
    for (i = 0; i < (int)(sizeof(skip) / sizeof(skip[0])); i++)
    {
        size_t tlen = wcslen(skip[i]);
        if (len == tlen && _wcsnicmp(name, skip[i], tlen) == 0) return TRUE;
    }
    return FALSE;
}

static void patch_colorkey_module(HMODULE mod)
{
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;
    int i, free_slot = -1;
    if (!mod || mod == self_inst) return;
    EnterCriticalSection(&lock);
    for (i = 0; i < 256; i++)
    {
        if (patched_ck_mods[i] == mod) { LeaveCriticalSection(&lock); return; }
        if (free_slot < 0 && !patched_ck_mods[i]) free_slot = i;
    }
    if (free_slot >= 0) patched_ck_mods[free_slot] = mod;
    LeaveCriticalSection(&lock);
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), "user32.dll")) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            void *rep = NULL;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (!strcmp(fn, "SetLayeredWindowAttributes"))
            {
                if (!r_SetLayeredWindowAttributes) r_SetLayeredWindowAttributes = (void *)iat->u1.Function;
                rep = (void *)se_SetLayeredWindowAttributes;
            }
            else if (!strcmp(fn, "UpdateLayeredWindow"))
            {
                if (!r_UpdateLayeredWindow) r_UpdateLayeredWindow = (void *)iat->u1.Function;
                rep = (void *)se_UpdateLayeredWindow;
            }
            if (!rep) continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)rep;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_any = TRUE;
        }
    }
    if (patched_any)
        TRACE("patched layered-window imports (%p)\n", (void *)mod);
}

typedef struct
{
    DWORD dwFlags;
    BOOL  fEnable;
    HRGN  hRgnBlur;
    BOOL  fTransitionOnMaximized;
} SE_DWM_BLURBEHIND;

static HRESULT WINAPI se_DwmIsCompositionEnabled(BOOL *pfEnabled)
{
    if (debug_layered)
    {
        fprintf(stderr, "memdc_gl layered: DwmIsCompositionEnabled -> FALSE (colorkey_fix=%d)\n", colorkey_fix);
        fflush(stderr);
    }
    if (pfEnabled) *pfEnabled = colorkey_fix ? FALSE : TRUE;
    return S_OK;
}

static HRESULT WINAPI se_DwmEnableBlurBehindWindow(HWND hwnd, const SE_DWM_BLURBEHIND *pBlurBehind)
{
    if (debug_layered)
    {
        wchar_t cls[32] = { 0 };
        if (hwnd) GetClassNameW(hwnd, cls, 31);
        fprintf(stderr, "memdc_gl layered: DwmEnableBlurBehindWindow(%p '%ls' flags=%#lx enable=%d rgn=%p)\n",
                hwnd, cls,
                pBlurBehind ? (unsigned long)pBlurBehind->dwFlags : 0ul,
                pBlurBehind ? (int)pBlurBehind->fEnable : -1,
                pBlurBehind ? (void *)pBlurBehind->hRgnBlur : NULL);
        fflush(stderr);
    }
    if (colorkey_fix && hwnd && IsWindow(hwnd) && pBlurBehind &&
        (pBlurBehind->dwFlags & 1) && pBlurBehind->fEnable &&
        (pBlurBehind->dwFlags & 2) && pBlurBehind->hRgnBlur)
    {
        HRGN copy = CreateRectRgn(0, 0, 0, 0);
        if (copy)
        {
            if (CombineRgn(copy, pBlurBehind->hRgnBlur, NULL, RGN_COPY) != ERROR)
            {
                if (!SetWindowRgn(hwnd, copy, TRUE)) DeleteObject(copy);
            }
            else
                DeleteObject(copy);
        }
    }
    return S_OK;
}

static LRESULT (WINAPI *r_DispatchMessageW)(const MSG *);
static BOOL (WINAPI *r_control_BitBlt)(HDC, int, int, int, int, HDC, int, int, DWORD);
static int  (__fastcall *orig_RadialMenu_OnInitDialog)(void *);
static void (__fastcall *orig_RadialMenu_ShowWindow)(void *, int);

static BOOL mshtml_adj_patched;
static volatile BOOL mshtml_loaded;   /* set by the DLL notification: asking for a DLL that is not loaded searches the disk */
static BSTR (WINAPI *p_SysAllocString)(const OLECHAR *);
static void (WINAPI *p_SysFreeString)(BSTR);
static HRESULT (WINAPI *orig_mshtml_getAdj)(IHTMLElement2 *, BSTR, BSTR *);
static HRESULT (WINAPI *orig_mshtml_repAdj)(IHTMLElement2 *, BSTR, BSTR, BSTR *);

static const GUID se_CLSID_HTMLDocument     = {0x25336920,0x03F9,0x11CF,{0x8F,0xD0,0x00,0xAA,0x00,0x68,0x6F,0x13}};
static const GUID se_IID_IHTMLDocument2     = {0x332C4425,0x26CB,0x11D0,{0xB4,0x83,0x00,0xC0,0x4F,0xD9,0x01,0x19}};
static const GUID se_IID_IHTMLElement       = {0x3050F1FF,0x98B5,0x11CF,{0xBB,0x82,0x00,0xAA,0x00,0xBD,0xCE,0x0B}};
static const GUID se_IID_IHTMLElement2      = {0x3050F434,0x98B5,0x11CF,{0xBB,0x82,0x00,0xAA,0x00,0xBD,0xCE,0x0B}};
static const GUID se_IID_IHTMLDOMNode       = {0x3050F5DA,0x98B5,0x11CF,{0xBB,0x82,0x00,0xAA,0x00,0xBD,0xCE,0x0B}};
static const GUID se_IID_IHTMLDOMTextNode   = {0x3050F4B1,0x98B5,0x11CF,{0xBB,0x82,0x00,0xAA,0x00,0xBD,0xCE,0x0B}};

/* Wine's mshtml.dll stubs IHTMLElement2::getAdjacentText and replaceAdjacentText with E_NOTIMPL,
 * which leaves generictooltip.html titles blank in Solid Edge's JHTMLToolTip. */
static HRESULT WINAPI se_HTMLElement2_getAdjacentText(IHTMLElement2 *iface, BSTR where, BSTR *outText)
{
    if (!outText) return E_POINTER;
    *outText = NULL;
    if (where && _wcsicmp(where, L"beforeEnd") == 0)
    {
        IHTMLDOMNode *node = NULL, *child = NULL;
        if (SUCCEEDED(IHTMLElement2_QueryInterface(iface, &se_IID_IHTMLDOMNode, (void **)&node)) && node)
        {
            if (SUCCEEDED(IHTMLDOMNode_get_lastChild(node, &child)) && child)
            {
                LONG ntype = 0;
                if (SUCCEEDED(IHTMLDOMNode_get_nodeType(child, &ntype)) && ntype == 3)
                {
                    IHTMLDOMTextNode *tn = NULL;
                    if (SUCCEEDED(IHTMLDOMNode_QueryInterface(child, &se_IID_IHTMLDOMTextNode, (void **)&tn)) && tn)
                    {
                        IHTMLDOMTextNode_get_data(tn, outText);
                        IHTMLDOMTextNode_Release(tn);
                    }
                }
                IHTMLDOMNode_Release(child);
            }
            IHTMLDOMNode_Release(node);
        }
        if (!*outText && p_SysAllocString) *outText = p_SysAllocString(L"");
        return S_OK;
    }
    return orig_mshtml_getAdj ? orig_mshtml_getAdj(iface, where, outText) : E_NOTIMPL;
}

static HRESULT WINAPI se_HTMLElement2_replaceAdjacentText(IHTMLElement2 *iface, BSTR where, BSTR newText, BSTR *oldText)
{
    if (oldText) *oldText = NULL;
    if (where && _wcsicmp(where, L"beforeEnd") == 0)
    {
        BOOL replaced = FALSE;
        IHTMLDOMNode *node = NULL, *child = NULL;
        if (SUCCEEDED(IHTMLElement2_QueryInterface(iface, &se_IID_IHTMLDOMNode, (void **)&node)) && node)
        {
            if (SUCCEEDED(IHTMLDOMNode_get_lastChild(node, &child)) && child)
            {
                LONG ntype = 0;
                if (SUCCEEDED(IHTMLDOMNode_get_nodeType(child, &ntype)) && ntype == 3)
                {
                    IHTMLDOMTextNode *tn = NULL;
                    if (SUCCEEDED(IHTMLDOMNode_QueryInterface(child, &se_IID_IHTMLDOMTextNode, (void **)&tn)) && tn)
                    {
                        if (oldText) IHTMLDOMTextNode_get_data(tn, oldText);
                        if (SUCCEEDED(IHTMLDOMTextNode_put_data(tn, newText ? newText : L"")))
                            replaced = TRUE;
                        IHTMLDOMTextNode_Release(tn);
                    }
                }
                IHTMLDOMNode_Release(child);
            }
            IHTMLDOMNode_Release(node);
        }
        if (!replaced)
        {
            IHTMLElement *el = NULL;
            if (SUCCEEDED(IHTMLElement2_QueryInterface(iface, &se_IID_IHTMLElement, (void **)&el)) && el)
            {
                IHTMLElement_insertAdjacentText(el, where, newText ? newText : L"");
                IHTMLElement_Release(el);
            }
        }
        if (oldText && !*oldText && p_SysAllocString) *oldText = p_SysAllocString(L"");
        return S_OK;
    }
    return orig_mshtml_repAdj ? orig_mshtml_repAdj(iface, where, newText, oldText) : E_NOTIMPL;
}

static void patch_mshtml_adjacent_text(void)
{
    typedef HRESULT (WINAPI *CoCreateInstance_t)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
    HMODULE h_ole32, h_oleaut;
    CoCreateInstance_t p_CoCreateInstance;
    IHTMLDocument2 *doc = NULL;
    IHTMLElement *div = NULL;
    IHTMLElement2 *el2 = NULL;
    BSTR tag;

    if (mshtml_adj_patched || !mshtml_adj_fix) return;
    h_ole32 = GetModuleHandleW(L"ole32.dll");
    h_oleaut = GetModuleHandleW(L"oleaut32.dll");
    if (!h_ole32 || !h_oleaut) return;
    p_CoCreateInstance = (CoCreateInstance_t)GetProcAddress(h_ole32, "CoCreateInstance");
    p_SysAllocString = (BSTR (WINAPI *)(const OLECHAR *))GetProcAddress(h_oleaut, "SysAllocString");
    p_SysFreeString = (void (WINAPI *)(BSTR))GetProcAddress(h_oleaut, "SysFreeString");
    if (!p_CoCreateInstance || !p_SysAllocString || !p_SysFreeString) return;

    mshtml_adj_patched = TRUE;
    if (FAILED(p_CoCreateInstance(&se_CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER,
                                  &se_IID_IHTMLDocument2, (void **)&doc)) || !doc)
        return;
    tag = p_SysAllocString(L"div");
    if (tag)
    {
        if (SUCCEEDED(IHTMLDocument2_createElement(doc, tag, &div)) && div)
        {
            if (SUCCEEDED(IHTMLElement_QueryInterface(div, &se_IID_IHTMLElement2, (void **)&el2)) && el2)
            {
                IHTMLElement2Vtbl *vt = (IHTMLElement2Vtbl *)el2->lpVtbl;
                DWORD prot;
                if (vt && vt->replaceAdjacentText != se_HTMLElement2_replaceAdjacentText &&
                    VirtualProtect(&vt->getAdjacentText, 2 * sizeof(void *), PAGE_READWRITE, &prot))
                {
                    orig_mshtml_getAdj = vt->getAdjacentText;
                    orig_mshtml_repAdj = vt->replaceAdjacentText;
                    vt->getAdjacentText = se_HTMLElement2_getAdjacentText;
                    vt->replaceAdjacentText = se_HTMLElement2_replaceAdjacentText;
                    VirtualProtect(&vt->getAdjacentText, 2 * sizeof(void *), prot, &prot);
                    TRACE("patched mshtml IHTMLElement2::get/replaceAdjacentText\n");
                }
                IHTMLElement2_Release(el2);
            }
            IHTMLElement_Release(div);
        }
        p_SysFreeString(tag);
    }
    IHTMLDocument2_Release(doc);
}

static HWND maxframe_hwnd;
static WNDPROC maxframe_orig_proc;
static BOOL maxframe_in_sync;

static void maxframe_snap_to_work_area(HWND hwnd)
{
    MONITORINFO mi;
    RECT wr, cr, rb;
    POINT c0 = { 0, 0 };
    int work_w, work_h;

    if (maxframe_in_sync || !hwnd || !IsWindow(hwnd) || !IsZoomed(hwnd)) return;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    if (GetWindowRgnBox(hwnd, &rb) != ERROR)
    {
        maxframe_in_sync = TRUE;
        SetWindowRgn(hwnd, NULL, FALSE);
        maxframe_in_sync = FALSE;
    }
    if (!GetWindowRect(hwnd, &wr) || !GetClientRect(hwnd, &cr)) return;
    ClientToScreen(hwnd, &c0);
    work_w = mi.rcWork.right - mi.rcWork.left;
    work_h = mi.rcWork.bottom - mi.rcWork.top;
    if (wr.left != mi.rcWork.left || wr.top != mi.rcWork.top ||
        wr.right != mi.rcWork.right || wr.bottom != mi.rcWork.bottom ||
        c0.x != mi.rcWork.left || c0.y != mi.rcWork.top ||
        cr.right != work_w || cr.bottom != work_h)
    {
        maxframe_in_sync = TRUE;
        SetWindowPos(hwnd, NULL, mi.rcWork.left, mi.rcWork.top, work_w, work_h,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        maxframe_in_sync = FALSE;
    }
}

static LRESULT CALLBACK maxframe_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC orig = maxframe_orig_proc ? maxframe_orig_proc : DefWindowProcW;

    if (msg == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
        maxframe_hwnd = NULL;
        maxframe_orig_proc = NULL;
        return CallWindowProcW(orig, hwnd, msg, wp, lp);
    }
    if (msg == WM_GETMINMAXINFO && lp)
    {
        LRESULT ret = CallWindowProcW(orig, hwnd, msg, wp, lp);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
        {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
        }
        return ret;
    }
    if (msg == WM_NCCALCSIZE && wp && lp && IsZoomed(hwnd))
    {
        NCCALCSIZE_PARAMS *ncp = (NCCALCSIZE_PARAMS *)lp;
        RECT orig_rc = ncp->rgrc[0];
        LRESULT ret = CallWindowProcW(orig, hwnd, msg, wp, lp);
        ncp->rgrc[0] = orig_rc;
        return ret;
    }
    if (msg == WM_SIZE || msg == WM_WINDOWPOSCHANGED)
    {
        LRESULT ret = CallWindowProcW(orig, hwnd, msg, wp, lp);
        if (!maxframe_in_sync && IsZoomed(hwnd))
        {
            RECT rb;
            if (GetWindowRgnBox(hwnd, &rb) != ERROR)
            {
                maxframe_in_sync = TRUE;
                SetWindowRgn(hwnd, NULL, FALSE);
                maxframe_in_sync = FALSE;
            }
            if (msg == WM_SIZE && wp == SIZE_MAXIMIZED)
                maxframe_snap_to_work_area(hwnd);
        }
        return ret;
    }
    return CallWindowProcW(orig, hwnd, msg, wp, lp);
}

static void ensure_maxframe_hook(HWND hint)
{
    HWND root;
    wchar_t cls[32] = { 0 };
    WNDPROC prev;

    if (!maxframe_fix || maxframe_hwnd || process_exiting()) return;
    root = find_main_root_hwnd(hint);
    if (!root || !IsWindow(root)) return;
    if (GetWindowThreadProcessId(root, NULL) != GetCurrentThreadId()) return;
    if (!GetClassNameW(root, cls, 31) || wcscmp(cls, L"EngineFrame") != 0) return;
    prev = (WNDPROC)SetWindowLongPtrW(root, GWLP_WNDPROC, (LONG_PTR)maxframe_wndproc);
    if (prev)
    {
        maxframe_orig_proc = prev;
        maxframe_hwnd = root;
        TRACE("maxframe hooked EngineFrame %p\n", root);
        if (IsZoomed(root))
            maxframe_snap_to_work_area(root);
    }
}

/* MEMDC_GL_HANGLOG=<ms> (off by default): when the UI thread handles no message for that long, print where it is as
 * module+offset lines, so that a long first-use pause can be traced to the component that causes it. */
static DWORD hanglog_tid;
static const BYTE *hanglog_stack_base;
static volatile LONG64 hanglog_stamp;

static void hanglog_print_stack(CONTEXT *ctx, const BYTE *snap, ULONG64 lo, size_t size, unsigned busy_ms)
{
    static const char *const waits[] = { "NtUserGetMessage", "NtUserWaitMessage" };
    HMODULE win32u = GetModuleHandleW(L"win32u.dll");
    ULONG64 delta = (ULONG64)snap - lo, img;
    char out[4096];
    int i, n, len;

    for (i = 0; i < (int)ARRAYSIZE(waits); i++)
    {
        ULONG64 f = win32u ? (ULONG64)GetProcAddress(win32u, waits[i]) : 0;
        if (f && ctx->Rip >= f && ctx->Rip < f + 32) return;   /* system call stub: waiting for input, not busy */
    }
    len = snprintf(out, sizeof(out), "memdc_gl: UI thread busy for %u ms:\n", busy_ms);
    for (n = 0; n < 48 && ctx->Rip && len < (int)sizeof(out) - 200; n++)
    {
        ULONG64 *regs[] = { &ctx->Rsp, &ctx->Rbp, &ctx->Rbx, &ctx->Rsi, &ctx->Rdi,
                            &ctx->R12, &ctx->R13, &ctx->R14, &ctx->R15 };
        char path[MAX_PATH] = "?";
        const char *name;
        HMODULE mod = NULL;
        RUNTIME_FUNCTION *rf;
        ULONG64 frame;
        void *data;

        /* the copied stack holds pointers into the original one */
        for (i = 0; i < (int)ARRAYSIZE(regs); i++)
            if (*regs[i] >= lo && *regs[i] < lo + size) *regs[i] += delta;
        if (ctx->Rsp < (ULONG64)snap || ctx->Rsp + 8 > (ULONG64)snap + size) break;

        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (const WCHAR *)ctx->Rip, &mod))
            GetModuleFileNameA(mod, path, sizeof(path));
        name = strrchr(path, '\\');
        len += snprintf(out + len, sizeof(out) - len, "    %.60s+0x%llx\n", name ? name + 1 : path,
                        (unsigned long long)(ctx->Rip - (ULONG64)mod));
        rf = RtlLookupFunctionEntry(ctx->Rip, &img, NULL);
        if (rf)
        {
            /* a function with a frame register is unwound through it: it must point into the copy */
            i = ((const BYTE *)(img + rf->UnwindData))[3] & 15;
            if (i)
            {
                ULONG64 fp = (&ctx->Rax)[i];
                if (fp < (ULONG64)snap || fp >= (ULONG64)snap + size) break;
            }
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, img, ctx->Rip, rf, ctx, &data, &frame, NULL);
        }
        else
        {
            ctx->Rip = *(ULONG64 *)ctx->Rsp;
            ctx->Rsp += 8;
        }
    }
    fputs(out, stderr);
    fflush(stderr);
}

static DWORD WINAPI hanglog_thread(void *arg)
{
    enum { SNAP = 256 * 1024, PAD = 1024 * 1024 };
    HANDLE ui = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, hanglog_tid);
    BYTE *snap = VirtualAlloc(NULL, SNAP + PAD, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    LONG64 last = 0;
    int samples = 0;
    (void)arg;
    if (!ui || !snap) return 0;
    for (;;)
    {
        static CONTEXT ctx;
        size_t size = 0;
        LONG64 stamp, now;
        Sleep((DWORD)hanglog_ms);
        stamp = InterlockedCompareExchange64(&hanglog_stamp, 0, 0);
        now = (LONG64)GetTickCount64();
        if (stamp != last) { last = stamp; samples = 0; }
        if (now - stamp < hanglog_ms || samples >= 20) continue;
        samples++;
        if (SuspendThread(ui) == (DWORD)-1) continue;
        /* Only copy while it is suspended: it may hold the heap or loader lock. */
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(ui, &ctx) && ctx.Rsp < (ULONG64)hanglog_stack_base)
        {
            size = (size_t)((ULONG64)hanglog_stack_base - ctx.Rsp);
            if (size > SNAP) size = SNAP;
            memcpy(snap, (const void *)ctx.Rsp, size);
        }
        ResumeThread(ui);
        if (size)
        {
            memset(snap + size, 0, PAD);
            hanglog_print_stack(&ctx, snap, ctx.Rsp, size + PAD, (unsigned)(now - stamp));
        }
    }
}

static void hanglog_alive(void)
{
    static LONG started;
    if (!InterlockedExchange(&started, 1))
    {
        MEMORY_BASIC_INFORMATION mbi;
        HANDLE t;
        hanglog_tid = GetCurrentThreadId();
        if (!VirtualQuery(&mbi, &mbi, sizeof(mbi))) return;
        hanglog_stack_base = (const BYTE *)mbi.BaseAddress + mbi.RegionSize;   /* end of this thread's stack */
        InterlockedExchange64(&hanglog_stamp, (LONG64)GetTickCount64());
        if ((t = CreateThread(NULL, 0, hanglog_thread, NULL, 0, NULL))) CloseHandle(t);
    }
    if (GetCurrentThreadId() == hanglog_tid) InterlockedExchange64(&hanglog_stamp, (LONG64)GetTickCount64());
}

/* The frame that a child window's corner size grip should resize, or NULL.
 * Windows resizes the enclosing sizeable window when a child without a sizing border reports HTBOTTOMRIGHT. Wine
 * sends SC_SIZE to the child itself, and Codejock's status bar (CXTPStatusBar::OnSysCommand) passes on only
 * SC_SIZE + WMSZ_BOTTOM (0xF006), not the corner's 0xF008, so dragging the grip did nothing to the main window. */
static HWND size_grip_frame(HWND hwnd, WPARAM hit)
{
    RECT cr, fr;
    HWND frame;
    int reach_x, reach_y;

    if (hit != HTBOTTOMRIGHT && hit != HTBOTTOMLEFT) return NULL;
    if (!(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) || (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME))
        return NULL;
    for (frame = GetAncestor(hwnd, GA_PARENT); frame && frame != GetDesktopWindow(); frame = GetAncestor(frame, GA_PARENT))
        if (GetWindowLongPtrW(frame, GWL_STYLE) & WS_THICKFRAME) break;
    if (!frame || frame == GetDesktopWindow() || IsZoomed(frame) || IsIconic(frame) || !IsWindowEnabled(frame))
        return NULL;
    /* only a grip in the frame's own corner */
    if (!GetWindowRect(hwnd, &cr) || !GetWindowRect(frame, &fr)) return NULL;
    reach_x = GetSystemMetrics(SM_CXVSCROLL) + GetSystemMetrics(SM_CXFRAME);
    reach_y = GetSystemMetrics(SM_CYHSCROLL) + GetSystemMetrics(SM_CYFRAME);
    if (fr.bottom - cr.bottom > reach_y) return NULL;
    if (hit == HTBOTTOMRIGHT ? fr.right - cr.right > reach_x : cr.left - fr.left > reach_x) return NULL;
    return frame;
}

static void wmgl_message_done(void);

static void ui_message_loop_waits(void)
{
    ui_bar_idle();
    ui_panel_idle();
}

static LRESULT WINAPI se_DispatchMessageW(const MSG *lpMsg)
{
    const void *caller = __builtin_return_address(0);
    MSG grip, menu, traced = { 0 }, *loop_msg = (MSG *)lpMsg;
    LRESULT ret;
    BOOL internal, was_move;
    HWND root = NULL;
    int was_click;
    if (hanglog_ms > 0) hanglog_alive();
    if (!ui_idle.tid && se_main_root) ui_idle.tid = GetWindowThreadProcessId(se_main_root, NULL);
    if (!ui_pad.started && ui_idle.tid && GetCurrentThreadId() == ui_idle.tid) ui_pad_start();
    if (ui_trace.on)
    {
        ui_trace_init(ui_idle.tid);
        ui_trace_begin(lpMsg);
        ui_calls_reset();
    }
    if (lpMsg) traced = *lpMsg;
    if (ui_echo.on && traced.hwnd && ui_echo_paints(traced.message) && GetCurrentThreadId() == ui_idle.tid)
        root = GetAncestor(traced.hwnd, GA_ROOT);
    internal = ui_idle_internal(lpMsg, caller);
    lpMsg = ui_ole_dispatch(lpMsg, &menu);
    if (sizegrip_fix && lpMsg && lpMsg->message == WM_NCLBUTTONDOWN && lpMsg->hwnd)
    {
        HWND frame = size_grip_frame(lpMsg->hwnd, lpMsg->wParam);
        if (frame)
        {
            grip = *lpMsg;
            grip.hwnd = frame;
            lpMsg = &grip;
        }
    }
    if (!wmgl_win_hook && wmgl_backstage && !process_exiting())
        ensure_wmgl_win_hook(lpMsg ? lpMsg->hwnd : NULL);
    if (!maxframe_hwnd && maxframe_fix && !process_exiting())
        ensure_maxframe_hook(lpMsg ? lpMsg->hwnd : NULL);
    if (!mshtml_adj_patched && mshtml_loaded && mshtml_adj_fix && !process_exiting())
        patch_mshtml_adjacent_text();
    was_move = ui_tools_begin(lpMsg);
    was_click = ui_bar_begin(lpMsg);
    ret = (r_DispatchMessageW ? r_DispatchMessageW : DispatchMessageW)(lpMsg);
    ui_bar_end(was_click);
    if (!process_exiting()) ui_panel_end(&traced);
    ui_tools_end(was_move);
    if (internal) ui_idle_dispatched(loop_msg, caller);
    wmgl_message_done();
    if (root && !process_exiting()) ui_echo_painted(traced.message, traced.hwnd, root);
    if (ui_trace.on)
    {
        ui_calls_report();
        ui_trace_end(&traced);
    }
    if (hanglog_ms > 0) hanglog_alive();
    return ret;
}

/* JRadialMenuDlg::OnInitDialog captures GetDC(GetDesktopWindow()) via BitBlt (control.dll+0x2ccfe0),
 * which returns solid black (0x000000) on macOS winemac.drv. Fill with neutral light UI gray instead. */
static BOOL WINAPI se_control_BitBlt(HDC hdcDst, int x, int y, int cx, int cy,
                                     HDC hdcSrc, int x1, int y1, DWORD rop)
{
    if (colorkey_fix && hdcDst && hdcSrc && rop == SRCCOPY && cx > 0 && cy > 0)
    {
        HWND src_wnd = WindowFromDC(hdcSrc);
        if (src_wnd && src_wnd == GetDesktopWindow())
        {
            static HBRUSH radial_bg_brush;
            RECT rc = { x, y, x + cx, y + cy };
            if (!radial_bg_brush)
                radial_bg_brush = CreateSolidBrush(RGB(241, 242, 244));
            FillRect(hdcDst, &rc, radial_bg_brush ? radial_bg_brush : (HBRUSH)(COLOR_BTNFACE + 1));
            if (debug_layered)
            {
                fprintf(stderr, "memdc_gl layered: replaced desktop BitBlt %dx%d in control.dll\n", cx, cy);
                fflush(stderr);
            }
            return TRUE;
        }
    }
    return (r_control_BitBlt ? r_control_BitBlt : BitBlt)(hdcDst, x, y, cx, cy, hdcSrc, x1, y1, rop);
}

/* Apply circular annulus (outer circle minus inner hole) HRGN to JRadialMenuDlg::m_hWnd (+0x40)
 * using JRadialMenuDlg's own outer radius (+0x1c8) and inner radius (+0x1cc).
 * JRadialMenuDlg uses SetCapture(), so mouse tracking works even with the center hole cut out. */
static void apply_radial_menu_dlg_rgn(void *self)
{
    HWND hwnd;
    int r_out, r_in;
    HRGN outer;

    if (!self || !colorkey_fix) return;
    hwnd = *(HWND *)((char *)self + 0x40);
    r_out = *(int *)((char *)self + 0x1c8);
    r_in = *(int *)((char *)self + 0x1cc);
    if (!hwnd || !IsWindow(hwnd) || r_out < 16 || r_out > 2000) return;

    outer = CreateEllipticRgn(0, 0, 2 * r_out, 2 * r_out);
    if (!outer) return;
    if (r_in > 4 && r_in < r_out - 4)
    {
        HRGN inner = CreateEllipticRgn(r_out - r_in, r_out - r_in, r_out + r_in, r_out + r_in);
        if (inner)
        {
            CombineRgn(outer, outer, inner, RGN_DIFF);
            DeleteObject(inner);
        }
    }
    if (!SetWindowRgn(hwnd, outer, TRUE))
        DeleteObject(outer);
    if (debug_layered)
    {
        fprintf(stderr, "memdc_gl layered: applied JRadialMenuDlg ring rgn (hwnd=%p r_out=%d r_in=%d)\n",
                hwnd, r_out, r_in);
        fflush(stderr);
    }
}

static int __fastcall se_RadialMenu_OnInitDialog(void *self)
{
    int ret = orig_RadialMenu_OnInitDialog(self);
    apply_radial_menu_dlg_rgn(self);
    return ret;
}

static void __fastcall se_RadialMenu_ShowWindow(void *self, int nCmdShow)
{
    if (nCmdShow != SW_HIDE)
        apply_radial_menu_dlg_rgn(self);
    orig_RadialMenu_ShowWindow(self, nCmdShow);
}

static void patch_dispatch_module(HMODULE mod)
{
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;

    if (!mod || !wmgl_backstage) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), "user32.dll")) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (!strcmp(fn, "DispatchMessageW"))
            {
                if ((void *)iat->u1.Function == (void *)se_DispatchMessageW) break;
                if (!r_DispatchMessageW) r_DispatchMessageW = (void *)iat->u1.Function;
                if (VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt))
                {
                    iat->u1.Function = (ULONG_PTR)se_DispatchMessageW;
                    VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
                    TRACE("patched DispatchMessageW (%p)\n", (void *)mod);
                }
                break;
            }
        }
    }
}

static void patch_dwm_module(HMODULE mod)
{
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;
    void **vt;
    void *fn_init, *fn_show;

    if (!mod || !colorkey_fix) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dd->VirtualAddress)
    {
        for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
        {
            IMAGE_THUNK_DATA *name, *iat;
            const char *dll_name = (const char *)(b + imp->Name);
            BOOL is_dwm = (_stricmp(dll_name, "dwmapi.dll") == 0);
            BOOL is_gdi = (_stricmp(dll_name, "gdi32.dll") == 0);
            if (!is_dwm && !is_gdi) continue;
            name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
            iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
            for (; name->u1.AddressOfData; name++, iat++)
            {
                const char *fn;
                void *rep = NULL;
                DWORD alt;
                if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
                fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
                if (is_dwm && !strcmp(fn, "DwmIsCompositionEnabled"))
                    rep = (void *)se_DwmIsCompositionEnabled;
                else if (is_dwm && !strcmp(fn, "DwmEnableBlurBehindWindow"))
                    rep = (void *)se_DwmEnableBlurBehindWindow;
                else if (is_gdi && !strcmp(fn, "BitBlt") && (void *)iat->u1.Function != (void *)se_control_BitBlt)
                {
                    if (!r_control_BitBlt) r_control_BitBlt = (void *)iat->u1.Function;
                    rep = (void *)se_control_BitBlt;
                }
                if (!rep) continue;
                if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
                iat->u1.Function = (ULONG_PTR)rep;
                VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
                patched_any = TRUE;
            }
        }
    }
    /* Hook JRadialMenuDlg vtable in control.dll so its square dialog gets a circular annulus region. */
    vt = (void **)GetProcAddress(mod, "??_7JRadialMenuDlg@@6BJDialog@@@");
    fn_init = (void *)GetProcAddress(mod, "?OnInitDialog@JRadialMenuDlg@@UEAAHXZ");
    fn_show = (void *)GetProcAddress(mod, "?ShowWindow@JRadialMenuDlg@@UEAAXH@Z");
    if (vt && fn_init && fn_show)
    {
        int s;
        for (s = 0; s < 140; s++)
        {
            DWORD alt;
            if (vt[s] == fn_init && !orig_RadialMenu_OnInitDialog)
            {
                if (VirtualProtect(&vt[s], sizeof(void *), PAGE_READWRITE, &alt))
                {
                    orig_RadialMenu_OnInitDialog = (int (__fastcall *)(void *))vt[s];
                    vt[s] = (void *)se_RadialMenu_OnInitDialog;
                    VirtualProtect(&vt[s], sizeof(void *), alt, &alt);
                    TRACE("hooked JRadialMenuDlg::OnInitDialog vtable[%d]\n", s);
                }
            }
            else if (vt[s] == fn_show && !orig_RadialMenu_ShowWindow)
            {
                if (VirtualProtect(&vt[s], sizeof(void *), PAGE_READWRITE, &alt))
                {
                    orig_RadialMenu_ShowWindow = (void (__fastcall *)(void *, int))vt[s];
                    vt[s] = (void *)se_RadialMenu_ShowWindow;
                    VirtualProtect(&vt[s], sizeof(void *), alt, &alt);
                    TRACE("hooked JRadialMenuDlg::ShowWindow vtable[%d]\n", s);
                }
            }
        }
    }
    if (patched_any)
        TRACE("patched dwmapi/radial imports (%p)\n", (void *)mod);
}

/* ---- Gecko xul.dll GetShortPathNameW 2-level LRU cache (MEMDC_GL_GECKO_SHORTPATH=1) ---- */
#define GSP_CACHE_CAP 512
#define GSP_PATH_CAP 512
#define GSP_TTL_MS 60000ULL
#define GSP_NEG_TTL_MS 2000ULL

struct gsp_entry
{
    WCHAR key[GSP_PATH_CAP];
    WCHAR comp[MAX_PATH];
    DWORD key_len;
    DWORD comp_len;
    DWORD key_hash;
    DWORD last_err;
    ULONGLONG tick_ms;
    UINT64 lru;
    BOOL used;
    BOOL negative;
    BOOL is_dir;
};

static struct gsp_entry gsp_cache[GSP_CACHE_CAP];
static UINT64 gsp_lru_seq;
static DWORD (WINAPI *orig_xul_GetShortPathNameW)(LPCWSTR, LPWSTR, DWORD);

static WCHAR gsp_towlower(WCHAR c)
{
    if (c >= L'A' && c <= L'Z') return (WCHAR)(c + (L'a' - L'A'));
    return c;
}

static DWORD gsp_fnv1a(const WCHAR *s, DWORD len)
{
    DWORD h = 2166136261u, i;
    for (i = 0; i < len; i++)
    {
        h ^= (DWORD)(unsigned short)s[i];
        h *= 16777619u;
    }
    return h;
}

static int gsp_find_locked(const WCHAR *lkey, DWORD key_len, DWORD hash)
{
    int i;
    for (i = 0; i < GSP_CACHE_CAP; i++)
    {
        if (gsp_cache[i].used && gsp_cache[i].key_hash == hash &&
            gsp_cache[i].key_len == key_len &&
            !memcmp(gsp_cache[i].key, lkey, (size_t)key_len * sizeof(WCHAR)))
            return i;
    }
    return -1;
}

static void gsp_store_locked(const WCHAR *lkey, DWORD key_len, DWORD hash,
                             const WCHAR *comp, DWORD comp_len,
                             BOOL negative, BOOL is_dir, DWORD last_err, ULONGLONG now)
{
    int i, slot = -1;
    UINT64 best_lru = (UINT64)-1;
    if (key_len >= GSP_PATH_CAP || comp_len >= MAX_PATH) return;
    slot = gsp_find_locked(lkey, key_len, hash);
    if (slot < 0)
    {
        for (i = 0; i < GSP_CACHE_CAP; i++)
        {
            if (!gsp_cache[i].used) { slot = i; break; }
            if (gsp_cache[i].lru < best_lru) { best_lru = gsp_cache[i].lru; slot = i; }
        }
    }
    if (slot < 0) return;
    memcpy(gsp_cache[slot].key, lkey, (size_t)(key_len + 1) * sizeof(WCHAR));
    if (!negative && comp)
        memcpy(gsp_cache[slot].comp, comp, (size_t)(comp_len + 1) * sizeof(WCHAR));
    else
        gsp_cache[slot].comp[0] = 0;
    gsp_cache[slot].key_len = key_len;
    gsp_cache[slot].comp_len = negative ? 0 : comp_len;
    gsp_cache[slot].key_hash = hash;
    gsp_cache[slot].last_err = last_err;
    gsp_cache[slot].tick_ms = now;
    gsp_cache[slot].lru = ++gsp_lru_seq;
    gsp_cache[slot].used = TRUE;
    gsp_cache[slot].negative = negative;
    gsp_cache[slot].is_dir = negative ? FALSE : is_dir;
}

static BOOL gsp_resolve_component(const WCHAR *canon, DWORD canon_len,
                                  WCHAR *out_comp, DWORD out_cap, DWORD *out_len, BOOL *out_is_dir)
{
    WCHAR lkey[GSP_PATH_CAP];
    WIN32_FIND_DATAW fd;
    HANDLE hf;
    DWORD i, hash, comp_len, attr, err, cached_err = 0;
    const WCHAR *comp;
    ULONGLONG now;
    int slot;
    BOOL stale = FALSE, was_neg = FALSE, hit = FALSE, is_dir = FALSE;

    if (canon_len <= 3 || canon_len >= GSP_PATH_CAP) return FALSE;
    for (i = 0; i < canon_len; i++) lkey[i] = gsp_towlower(canon[i]);
    lkey[canon_len] = 0;
    hash = gsp_fnv1a(lkey, canon_len);
    now = GetTickCount64();

    EnterCriticalSection(&gsp_cs);
    slot = gsp_find_locked(lkey, canon_len, hash);
    if (slot >= 0)
    {
        ULONGLONG ttl = gsp_cache[slot].negative ? GSP_NEG_TTL_MS : GSP_TTL_MS;
        if (now - gsp_cache[slot].tick_ms < ttl)
        {
            gsp_cache[slot].lru = ++gsp_lru_seq;
            hit = TRUE;
            was_neg = gsp_cache[slot].negative;
            if (was_neg)
            {
                cached_err = gsp_cache[slot].last_err;
            }
            else if (gsp_cache[slot].comp_len < out_cap)
            {
                memcpy(out_comp, gsp_cache[slot].comp, (size_t)(gsp_cache[slot].comp_len + 1) * sizeof(WCHAR));
                *out_len = gsp_cache[slot].comp_len;
                *out_is_dir = gsp_cache[slot].is_dir;
            }
            else
            {
                hit = FALSE;
            }
        }
        else
        {
            stale = TRUE;
            was_neg = gsp_cache[slot].negative;
        }
    }
    LeaveCriticalSection(&gsp_cs);

    if (hit)
    {
        if (perf || perf_ui) InterlockedIncrement(&perf_gsp_hits);
        if (was_neg)
        {
            SetLastError(cached_err);
            return FALSE;
        }
        return TRUE;
    }

    if (stale && !was_neg)
    {
        attr = GetFileAttributesW(canon);
        if (attr == INVALID_FILE_ATTRIBUTES)
        {
            err = GetLastError();
            EnterCriticalSection(&gsp_cs);
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME)
                gsp_store_locked(lkey, canon_len, hash, NULL, 0, TRUE, FALSE, err, now);
            else
            {
                slot = gsp_find_locked(lkey, canon_len, hash);
                if (slot >= 0) gsp_cache[slot].used = FALSE;
            }
            LeaveCriticalSection(&gsp_cs);
            SetLastError(err);
            return FALSE;
        }
        is_dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        {
            BOOL refreshed = FALSE;
            EnterCriticalSection(&gsp_cs);
            slot = gsp_find_locked(lkey, canon_len, hash);
            if (slot >= 0 && !gsp_cache[slot].negative && gsp_cache[slot].comp_len < out_cap)
            {
                gsp_cache[slot].tick_ms = now;
                gsp_cache[slot].lru = ++gsp_lru_seq;
                gsp_cache[slot].is_dir = is_dir;
                memcpy(out_comp, gsp_cache[slot].comp, (size_t)(gsp_cache[slot].comp_len + 1) * sizeof(WCHAR));
                *out_len = gsp_cache[slot].comp_len;
                *out_is_dir = is_dir;
                refreshed = TRUE;
            }
            LeaveCriticalSection(&gsp_cs);
            if (refreshed)
            {
                if (perf || perf_ui) InterlockedIncrement(&perf_gsp_hits);
                return TRUE;
            }
        }
    }

    if (perf || perf_ui) InterlockedIncrement(&perf_gsp_misses);
    /* MUST use FindExInfoStandard so cAlternateFileName is populated. */
    hf = FindFirstFileExW(canon, FindExInfoStandard, &fd, FindExSearchNameMatch, NULL, 0);
    if (hf == INVALID_HANDLE_VALUE)
    {
        err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME)
        {
            EnterCriticalSection(&gsp_cs);
            gsp_store_locked(lkey, canon_len, hash, NULL, 0, TRUE, FALSE, err, now);
            LeaveCriticalSection(&gsp_cs);
        }
        SetLastError(err);
        return FALSE;
    }
    FindClose(hf);

    comp = fd.cAlternateFileName[0] ? fd.cAlternateFileName : fd.cFileName;
    comp_len = (DWORD)wcslen(comp);
    is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (comp_len >= MAX_PATH || comp_len >= out_cap) return FALSE;

    EnterCriticalSection(&gsp_cs);
    gsp_store_locked(lkey, canon_len, hash, comp, comp_len, FALSE, is_dir, 0, now);
    LeaveCriticalSection(&gsp_cs);

    memcpy(out_comp, comp, (size_t)(comp_len + 1) * sizeof(WCHAR));
    *out_len = comp_len;
    *out_is_dir = is_dir;
    return TRUE;
}

static DWORD WINAPI se_xul_GetShortPathNameW(LPCWSTR lpszLongPath, LPWSTR lpszShortPath, DWORD cchBuffer)
{
    WCHAR canon[GSP_PATH_CAP], res[GSP_PATH_CAP], comp[MAX_PATH];
    DWORD len, i, canon_len = 3, res_len = 2;
    BOOL cur_is_dir = TRUE;
    DWORD (WINAPI *orig)(LPCWSTR, LPWSTR, DWORD) = orig_xul_GetShortPathNameW;

    if (!orig)
        orig = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetShortPathNameW");
    if (!gecko_shortpath || !lpszLongPath || !lpszLongPath[0])
        return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;

    len = (DWORD)wcslen(lpszLongPath);
    if (len <= 3 || len >= GSP_PATH_CAP - 4 ||
        !((lpszLongPath[0] >= L'A' && lpszLongPath[0] <= L'Z') ||
          (lpszLongPath[0] >= L'a' && lpszLongPath[0] <= L'z')) ||
        lpszLongPath[1] != L':' || (lpszLongPath[2] != L'\\' && lpszLongPath[2] != L'/'))
        return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;

    for (i = 2; i < len; i++)
    {
        WCHAR c = lpszLongPath[i];
        if (c == L':' || c == L'*' || c == L'?')
            return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
    }

    /* Resolve component-by-component left-to-right, preserving '/', '\', '\\', '.' and '..' verbatim like Wine. */
    canon[0] = lpszLongPath[0];
    canon[1] = L':';
    canon[2] = L'\\';
    canon[3] = 0;
    res[0] = lpszLongPath[0];
    res[1] = L':';
    res[2] = 0;
    i = 2;
    while (i < len)
    {
        DWORD start, clen, comp_len = 0;
        BOOL is_dir = FALSE;

        if (lpszLongPath[i] == L'\\' || lpszLongPath[i] == L'/')
        {
            if (!cur_is_dir)
                return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
            while (i < len && (lpszLongPath[i] == L'\\' || lpszLongPath[i] == L'/'))
            {
                if (res_len + 1 >= GSP_PATH_CAP - 1)
                    return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
                res[res_len++] = lpszLongPath[i++];
            }
            if (i >= len) break;
        }

        if (!cur_is_dir)
            return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;

        start = i;
        while (i < len && lpszLongPath[i] != L'\\' && lpszLongPath[i] != L'/') i++;
        clen = i - start;

        if (clen == 1 && lpszLongPath[start] == L'.')
        {
            if (res_len + 1 >= GSP_PATH_CAP - 1)
                return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
            res[res_len++] = L'.';
        }
        else if (clen == 2 && lpszLongPath[start] == L'.' && lpszLongPath[start + 1] == L'.')
        {
            if (res_len + 2 >= GSP_PATH_CAP - 1)
                return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
            res[res_len++] = L'.';
            res[res_len++] = L'.';
            while (canon_len > 3 && canon[canon_len - 1] != L'\\') canon_len--;
            if (canon_len > 3) canon_len--;
            canon[canon_len] = 0;
            cur_is_dir = TRUE;
        }
        else
        {
            if (canon_len > 3)
            {
                if (canon_len + 1 >= GSP_PATH_CAP - 1)
                    return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
                canon[canon_len++] = L'\\';
            }
            if (canon_len + clen >= GSP_PATH_CAP - 1)
                return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
            memcpy(canon + canon_len, lpszLongPath + start, (size_t)clen * sizeof(WCHAR));
            canon_len += clen;
            canon[canon_len] = 0;

            if (!gsp_resolve_component(canon, canon_len, comp, MAX_PATH, &comp_len, &is_dir))
                return 0;

            if (res_len + comp_len >= GSP_PATH_CAP - 1)
                return orig ? orig(lpszLongPath, lpszShortPath, cchBuffer) : 0;
            memcpy(res + res_len, comp, (size_t)comp_len * sizeof(WCHAR));
            res_len += comp_len;
            cur_is_dir = is_dir;
        }
    }
    res[res_len] = 0;

    if (!lpszShortPath || cchBuffer <= res_len)
        return res_len + 1;
    memcpy(lpszShortPath, res, (size_t)(res_len + 1) * sizeof(WCHAR));
    return res_len;
}

static void patch_xul_module(HMODULE mod)
{
    static HMODULE patched_xul;
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;

    if (!mod || mod == patched_xul || !gecko_shortpath) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        const char *dll = (const char *)(b + imp->Name);
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp(dll, "kernel32.dll") && _strnicmp(dll, "api-ms-win-core-file-", 21))
            continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (strcmp(fn, "GetShortPathNameW") != 0) continue;
            if (!orig_xul_GetShortPathNameW)
                orig_xul_GetShortPathNameW = (void *)iat->u1.Function;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)se_xul_GetShortPathNameW;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_any = TRUE;
        }
    }
    if (patched_any)
    {
        patched_xul = mod;
        TRACE("patched xul.dll GetShortPathNameW (%p)\n", (void *)mod);
    }
}

/* ---- ToolkitPro SHAppBarMessage & SetWindowRgn IAT hooks ---- */
#define SE_ABM_GETSTATE 4
#define SE_ABM_GETAUTOHIDEBAR 7
static UINT_PTR (WINAPI *orig_SHAppBarMessage)(DWORD, void *);
static int (WINAPI *orig_toolkitpro_SetWindowRgn)(HWND, HRGN, BOOL);

static UINT_PTR WINAPI se_SHAppBarMessage(DWORD dwMessage, void *pData)
{
    if (fast_appbar && (dwMessage == SE_ABM_GETSTATE || dwMessage == SE_ABM_GETAUTOHIDEBAR))
        return 0;
    return orig_SHAppBarMessage ? orig_SHAppBarMessage(dwMessage, pData) : 0;
}

static int WINAPI se_toolkitpro_SetWindowRgn(HWND hwnd, HRGN hRgn, BOOL bRedraw)
{
    RECT rb;
    /* While the window is being maximized it still has its rounded region: let that change through, maxframe_wndproc
     * removes the region afterwards. Taking it away here made the window fall back to its normal size (X11 driver). */
    if (maxframe_fix && maxframe_hwnd && hwnd == maxframe_hwnd && IsZoomed(hwnd) &&
        GetWindowRgnBox(hwnd, &rb) == ERROR)
    {
        if (hRgn) DeleteObject(hRgn);
        return 1;
    }
    return (orig_toolkitpro_SetWindowRgn ? orig_toolkitpro_SetWindowRgn : SetWindowRgn)(hwnd, hRgn, bRedraw);
}

static void patch_toolkitpro_module(HMODULE mod)
{
    static HMODULE patched_xtp;
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;

    if (!mod || mod == patched_xtp) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        const char *dll = (const char *)(b + imp->Name);
        BOOL is_shell = (_stricmp(dll, "shell32.dll") == 0);
        BOOL is_user = (_stricmp(dll, "user32.dll") == 0);
        IMAGE_THUNK_DATA *name, *iat;
        if (!is_shell && !is_user) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            void *rep = NULL;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (is_shell && !strcmp(fn, "SHAppBarMessage"))
            {
                if (!orig_SHAppBarMessage) orig_SHAppBarMessage = (void *)iat->u1.Function;
                rep = (void *)se_SHAppBarMessage;
            }
            else if (is_user && !strcmp(fn, "SetWindowRgn"))
            {
                if (!orig_toolkitpro_SetWindowRgn) orig_toolkitpro_SetWindowRgn = (void *)iat->u1.Function;
                rep = (void *)se_toolkitpro_SetWindowRgn;
            }
            if (!rep) continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)rep;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_any = TRUE;
        }
    }
    if (patched_any)
    {
        patched_xtp = mod;
        TRACE("patched ToolkitPro SHAppBarMessage/SetWindowRgn (%p)\n", (void *)mod);
    }
}

/* ---- RENDER.DLL GetAsyncKeyState 25ms cache (MEMDC_GL_FAST_RENDER_KEYS=0 disables) ---- */
static SHORT (WINAPI *orig_render_GetAsyncKeyState)(int);
static volatile LONG64 rkey_slot[256];

static SHORT WINAPI se_render_GetAsyncKeyState(int vKey)
{
    ULONGLONG now;
    LONG64 cur, packed;
    SHORT val;

    if (!fast_render_keys || vKey < 0 || vKey >= 256)
        return (orig_render_GetAsyncKeyState ? orig_render_GetAsyncKeyState : GetAsyncKeyState)(vKey);
    now = GetTickCount64();
    if (!(vKey == VK_ESCAPE && (rkey_slot[VK_SHIFT] & 0x8000)))
    {
        cur = rkey_slot[vKey];
        if (cur)
        {
            ULONGLONG ts = (ULONGLONG)cur >> 16;
            if (now - ts < 25)
            {
                if (perf || perf_ui) InterlockedIncrement(&perf_rkey_hit);
                return (SHORT)((USHORT)(cur & 0xFFFF) & ~1);
            }
        }
    }
    val = (orig_render_GetAsyncKeyState ? orig_render_GetAsyncKeyState : GetAsyncKeyState)(vKey);
    packed = (LONG64)((now << 16) | (USHORT)val);
    InterlockedExchange64(&rkey_slot[vKey], packed);
    if (perf || perf_ui) InterlockedIncrement(&perf_rkey_real);
    return val;
}

/* The copy of the view that ui_post.h put off: from the window's buffer to its GDI pixels. */
static void ui_post_copy(ui_post_view *v)
{
    static HDC mem;
    static HBITMAP bmp;
    static void *bits;
    static int bw, bh;
    static const GLenum pack[] = { GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH_, GL_PACK_SKIP_ROWS_, GL_PACK_SKIP_PIXELS_ };
    HWND wnd = WindowFromDC(v->dc);
    HDC dc = v->dc, old_dc = r_GetCurrentDC();
    HGLRC rc = v->rc, old_rc = r_GetCurrentContext();
    GLint old[4], read_buffer = GL_BACK, read_fbo = 0, i;
    int w = v->w, h = v->h;
    RECT client;
    BOOL other = old_dc != dc || old_rc != rc;

    if (process_exiting() || !wnd || current_md() || !GetClientRect(wnd, &client) || client.bottom != h ||
        ((client.right + 3) & ~3) != w)
    {
        v->dc = NULL;           /* the next redraw makes its own copy again */
        return;
    }
    if (bw != w || bh != h)
    {
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, h, 1, 24, BI_RGB } };
        HBITMAP n = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (!n) return;
        if (!mem) mem = CreateCompatibleDC(NULL);
        SelectObject(mem, n);
        if (bmp) DeleteObject(bmp);
        bmp = n;
        bw = w;
        bh = h;
    }
    if (other && !wglMakeCurrent(dc, rc)) return;
    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &read_fbo);
    if (!read_fbo)
    {
        r_glGetIntegerv(GL_READ_BUFFER, &read_buffer);
        for (i = 0; i < 4; i++) { r_glGetIntegerv(pack[i], &old[i]); r_glPixelStorei(pack[i], i ? 0 : 4); }
        if (read_buffer != GL_BACK) glReadBuffer(GL_BACK);
        glReadPixels(0, 0, w, h, GL_BGR, GL_UNSIGNED_BYTE, bits);
        if (read_buffer != GL_BACK) glReadBuffer(read_buffer);
        for (i = 0; i < 4; i++) r_glPixelStorei(pack[i], old[i]);
        ui_post.BitBlt(dc, 0, 0, client.right, h, mem, 0, 0, SRCCOPY);
        ui_post.late++;
        if (ui_trace.on && (ui_post.late == 1 || ui_post.late % 100 == 0))
            fprintf(stderr, "ui   copies of the view left out: %ld, made later: %ld\n", ui_post.skipped, ui_post.late);
    }
    if (other) wglMakeCurrent(old_dc, old_rc);
}

static void ui_post_late(void)
{
    ui_post_view *v;
    while ((v = ui_post_next())) ui_post_copy(v);
}

static void ui_post_patch(HMODULE mod)
{
    if (!mod || ui_post.mod || !ui_post.on) return;
    ui_post.BitBlt = BitBlt;
    if (!ui_patch_import(mod, "gdi32.dll", "BitBlt", (void *)ui_post_BitBlt)) return;
    ui_post.size = ((IMAGE_NT_HEADERS *)((BYTE *)mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew))->OptionalHeader.SizeOfImage;
    ui_idle_late_wait = ui_post_wait;
    ui_idle_late = ui_post_late;
    ui_post.mod = (BYTE *)mod;
}

static void patch_render_module(HMODULE mod)
{
    static HMODULE patched_render;
    BYTE *b;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    BOOL patched_any = FALSE;

    if (!mod || mod == patched_render || !fast_render_keys) return;
    b = (BYTE *)mod;
    dos = (IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        const char *dll = (const char *)(b + imp->Name);
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp(dll, "user32.dll")) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            const char *fn;
            DWORD alt;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name;
            if (strcmp(fn, "GetAsyncKeyState") != 0) continue;
            if (!orig_render_GetAsyncKeyState)
                orig_render_GetAsyncKeyState = (void *)iat->u1.Function;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &alt)) continue;
            iat->u1.Function = (ULONG_PTR)se_render_GetAsyncKeyState;
            VirtualProtect(&iat->u1.Function, sizeof(void *), alt, &alt);
            patched_any = TRUE;
        }
    }
    if (patched_any)
    {
        patched_render = mod;
        TRACE("patched render.dll GetAsyncKeyState (%p)\n", (void *)mod);
    }
}

static void record_visual_bounds(HMODULE mod)
{
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    if (!mod) return;
    dos = (IMAGE_DOS_HEADER *)mod;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)((BYTE *)mod + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    visual_mod_base = (BYTE *)mod;
    visual_mod_end = (BYTE *)mod + nt->OptionalHeader.SizeOfImage;
}

static void CALLBACK trnsup_dll_notify_cb(ULONG reason, const SE_LDR_DLL_NOTIFICATION_DATA *data, PVOID ctx)
{
    (void)ctx;
    if (reason != 1 || !data || !data->Loaded.BaseDllName || !data->Loaded.BaseDllName->Buffer) return;
    if (data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
        _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"TRNSUP.dll", 10) == 0)
    {
        patch_trnsup_module((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length == 7 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"xul.dll", 7) == 0)
    {
        patch_xul_module((HMODULE)data->Loaded.DllBase);
        patch_dispatch_module((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"urlmon.dll", 10) == 0)
    {
        patch_dispatch_module((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"render.dll", 10) == 0)
    {
        patch_render_module((HMODULE)data->Loaded.DllBase);
        ui_post_patch((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"Visual.dll", 10) == 0)
    {
        record_visual_bounds((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length >= 10 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"ToolkitPro", 10) == 0)
    {
        patch_toolkitpro_module((HMODULE)data->Loaded.DllBase);
        install_xtp_atlas_fix();
        install_xtp_panel_fix();
    }
    else if (data->Loaded.BaseDllName->Length == 11 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"sheetvw.dvx", 11) == 0)
    {
        patch_sheetvw_module((HMODULE)data->Loaded.DllBase);
        ui_pad_patch_sheet((HMODULE)data->Loaded.DllBase);
    }
    else if (data->Loaded.BaseDllName->Length == 8 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"view.dvx", 8) == 0)
    {
        ui_pad_patch((HMODULE)data->Loaded.DllBase);
    }
    else if (debug && data->Loaded.BaseDllName->Length == 9 * sizeof(wchar_t) &&
             _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"JUtil.dll", 9) == 0)
    {
        patch_jutil_hrerr((HMODULE)data->Loaded.DllBase);
    }
    if ((data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
         _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"mfc140u.dll", 11) == 0) ||
        (data->Loaded.BaseDllName->Length == 11 * sizeof(wchar_t) &&
         _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"mfc140u.dll", 11) == 0) ||
        (data->Loaded.BaseDllName->Length == 11 * sizeof(wchar_t) &&
         _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"jengine.dll", 11) == 0))
    {
        patch_dispatch_module((HMODULE)data->Loaded.DllBase);
        if (_wcsnicmp(data->Loaded.BaseDllName->Buffer, L"jengine.dll", 11) == 0)
        {
            ui_idle_patch((HMODULE)data->Loaded.DllBase);
            ui_tools_patch_onscreen((HMODULE)data->Loaded.DllBase);
            ui_web_patch((HMODULE)data->Loaded.DllBase);
        }
    }
    if (ui_trace.on)
    {
        static const wchar_t *const timed[] = { L"ToolkitPro2410vc170x64U.dll", L"mfc140u.dll", L"control.dll",
                                                L"cmdspt.dll", L"jengine.dll", L"i2d.dcx", L"dslctrl.dll" };
        int i;
        for (i = 0; i < (int)(sizeof(timed) / sizeof(timed[0])); i++)
            if (data->Loaded.BaseDllName->Length == wcslen(timed[i]) * sizeof(wchar_t) &&
                !_wcsnicmp(data->Loaded.BaseDllName->Buffer, timed[i], wcslen(timed[i])))
                ui_calls_patch((HMODULE)data->Loaded.DllBase);
    }
    if (data->Loaded.BaseDllName->Length == 11 * sizeof(wchar_t) &&
        _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"shell32.dll", 11) == 0)
        ui_suggest_patch((HMODULE)data->Loaded.DllBase);
    if (ui_tools_has_commands(data->Loaded.BaseDllName->Buffer, data->Loaded.BaseDllName->Length / sizeof(wchar_t)))
        ui_tools_patch_timers((HMODULE)data->Loaded.DllBase);
    if (data->Loaded.BaseDllName->Length >= 11 * sizeof(wchar_t) &&
        _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"partDcx", 7) == 0)      /* partDcx.dll, partDcxdm.dll */
        ui_panel_patch((HMODULE)data->Loaded.DllBase);
    if (data->Loaded.BaseDllName->Length == 7 * sizeof(wchar_t) &&
        _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"i2d.dcx", 7) == 0)
    {
        ui_bar_patch((HMODULE)data->Loaded.DllBase);
    }
    if ((data->Loaded.BaseDllName->Length == 11 * sizeof(wchar_t) &&
         _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"control.dll", 11) == 0) ||
        (data->Loaded.BaseDllName->Length == 7 * sizeof(wchar_t) &&
         _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"hbr.dll", 7) == 0))
    {
        patch_dwm_module((HMODULE)data->Loaded.DllBase);
    }
    if (data->Loaded.BaseDllName->Length == 10 * sizeof(wchar_t) &&
        _wcsnicmp(data->Loaded.BaseDllName->Buffer, L"mshtml.dll", 10) == 0)
    {
        mshtml_loaded = TRUE;
    }
    if (!win32u_layered_hooked && !is_system_dll_name(data->Loaded.BaseDllName->Buffer, data->Loaded.BaseDllName->Length))
    {
        patch_colorkey_module((HMODULE)data->Loaded.DllBase);
    }
}

static BOOL install_win32u_syscall_hook(HMODULE win32u, const char *name, void *detour, void **out_tramp)
{
    BYTE *target, *tramp;
    DWORD old_prot;
    uint64_t addr;

    if (!win32u || !name || !detour || !out_tramp) return FALSE;
    target = (BYTE *)GetProcAddress(win32u, name);
    if (!target) return FALSE;
    /* Verify Wine x64 syscall stub prologue:
     *   0x00: 4c 8b d1                   mov %rcx, %r10
     *   0x03: b8 XX XX 00 00             mov $num, %eax
     *   0x08: f6 04 25 08 03 fe 7f 01    testb $1, 0x7ffe0308
     * Total 16 bytes, zero RIP-relative offsets, zero branches. */
    if (!(target[0] == 0x4c && target[1] == 0x8b && target[2] == 0xd1 &&
          target[3] == 0xb8 && target[6] == 0x00 && target[7] == 0x00 &&
          target[8] == 0xf6 && target[9] == 0x04 && target[10] == 0x25))
        return FALSE;

    tramp = (BYTE *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) return FALSE;
    memcpy(tramp, target, 16);
    tramp[16] = 0xFF;
    tramp[17] = 0x25;
    tramp[18] = 0x00; tramp[19] = 0x00; tramp[20] = 0x00; tramp[21] = 0x00;
    addr = (uint64_t)(uintptr_t)(target + 16);
    memcpy(tramp + 22, &addr, 8);
    FlushInstructionCache(GetCurrentProcess(), tramp, 30);

    if (!VirtualProtect(target, 16, PAGE_EXECUTE_READWRITE, &old_prot))
    {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return FALSE;
    }
    *out_tramp = tramp;
    target[0] = 0xFF;
    target[1] = 0x25;
    target[2] = 0x00; target[3] = 0x00; target[4] = 0x00; target[5] = 0x00;
    addr = (uint64_t)(uintptr_t)detour;
    memcpy(target + 6, &addr, 8);
    target[14] = 0x90;
    target[15] = 0x90;
    VirtualProtect(target, 16, old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), target, 16);
    TRACE("inline-hooked win32u!%s (%p -> %p, tramp=%p)\n", name, target, detour, tramp);
    return TRUE;
}

static void setup_trnsup_hook(void)
{
    static const wchar_t *const ck_dlls[] = {
        L"Edge.exe", L"mfc140u.dll", L"ToolkitPro2410vc170x64U.dll", L"control.dll", L"jengine.dll",
        L"partDcxdm.dll", L"partDcx.dll", L"draftDcx.dll", L"asmDcx.dll", L"psmDcx.dll",
        L"hbr.dll", L"cmdspt.dll", L"sheetvw.dvx", L"view.dvx"
    };
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    HMODULE win32u = GetModuleHandleW(L"win32u.dll");
    HMODULE trn = GetModuleHandleW(L"TRNSUP.dll");
    HMODULE svw = GetModuleHandleW(L"sheetvw.dvx");
    HMODULE jut = debug ? GetModuleHandleW(L"JUtil.dll") : NULL;
    HMODULE ctl = GetModuleHandleW(L"control.dll");
    HMODULE hbr = GetModuleHandleW(L"hbr.dll");
    HMODULE mfc = GetModuleHandleW(L"mfc140u.dll");
    HMODULE jen = GetModuleHandleW(L"jengine.dll");
    HMODULE xul = GetModuleHandleW(L"xul.dll");
    HMODULE url = GetModuleHandleW(L"urlmon.dll");
    HMODULE rnd = GetModuleHandleW(L"render.dll");
    HMODULE xtp = GetModuleHandleW(L"ToolkitPro2410vc170x64U.dll");
    HMODULE vis = GetModuleHandleW(L"Visual.dll");
    int i;
    if (trn) patch_trnsup_module(trn);
    if (svw) patch_sheetvw_module(svw);
    ui_pad_patch(GetModuleHandleW(L"view.dvx"));
    ui_pad_patch_sheet(GetModuleHandleW(L"sheetvw.dvx"));
    if (jut) patch_jutil_hrerr(jut);
    if (ctl) patch_dwm_module(ctl);
    if (hbr) patch_dwm_module(hbr);
    if (mfc) patch_dispatch_module(mfc);
    if (jen) { patch_dispatch_module(jen); ui_idle_patch(jen); ui_tools_patch_onscreen(jen); ui_web_patch(jen); }
    {
        static const wchar_t *const cmds[] = { L"acasm.dcx", L"i2d.dcx", L"partDcx.dll", L"profDcx.dll", L"pshrDcx.dll",
                                               L"AsmDvx.dll", L"CMDSPT2D.dll" };
        for (i = 0; i < (int)(sizeof(cmds) / sizeof(cmds[0])); i++) ui_tools_patch_timers(GetModuleHandleW(cmds[i]));
    }
    ui_bar_patch(GetModuleHandleW(L"i2d.dcx"));
    ui_suggest_patch(GetModuleHandleW(L"shell32.dll"));
    ui_panel_patch(GetModuleHandleW(L"partDcx.dll"));
    ui_panel_patch(GetModuleHandleW(L"partDcxdm.dll"));
    ui_calls_patch(xtp);
    ui_calls_patch(mfc);
    ui_calls_patch(ctl);
    ui_calls_patch(jen);
    ui_calls_patch(GetModuleHandleW(L"cmdspt.dll"));
    ui_calls_patch(GetModuleHandleW(L"i2d.dcx"));
    ui_calls_patch(GetModuleHandleW(L"dslctrl.dll"));
    if (GetModuleHandleW(L"mshtml.dll")) mshtml_loaded = TRUE;
    if (xul) { patch_xul_module(xul); patch_dispatch_module(xul); }
    if (url) patch_dispatch_module(url);
    if (rnd) { patch_render_module(rnd); ui_post_patch(rnd); }
    if (xtp) { patch_toolkitpro_module(xtp); install_xtp_atlas_fix(); install_xtp_panel_fix(); }
    if (vis) record_visual_bounds(vis);
    if (!win32u) win32u = LoadLibraryW(L"win32u.dll");
    if (win32u)
    {
        BOOL ok1 = install_win32u_syscall_hook(win32u, "NtUserSetLayeredWindowAttributes",
                                               (void *)se_SetLayeredWindowAttributes,
                                               (void **)&r_NtUserSetLayeredWindowAttributes);
        BOOL ok2 = install_win32u_syscall_hook(win32u, "NtUserUpdateLayeredWindow",
                                               (void *)se_NtUserUpdateLayeredWindow,
                                               (void **)&r_NtUserUpdateLayeredWindow);
        win32u_layered_hooked = (ok1 && ok2);
    }
    if (!win32u_layered_hooked)
    {
        for (i = 0; i < (int)(sizeof(ck_dlls) / sizeof(ck_dlls[0])); i++)
        {
            HMODULE m = GetModuleHandleW(ck_dlls[i]);
            if (m) patch_colorkey_module(m);
        }
    }
    if (ntdll && !trnsup_dll_cookie)
    {
        SE_LdrRegisterDllNotification_fn reg =
            (SE_LdrRegisterDllNotification_fn)GetProcAddress(ntdll, "LdrRegisterDllNotification");
        if (reg) reg(0, trnsup_dll_notify_cb, NULL, &trnsup_dll_cookie);
    }
}

static void remove_trnsup_hook(void)
{
    HMODULE ntdll;
    if (!trnsup_dll_cookie) return;
    ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll)
    {
        SE_LdrUnregisterDllNotification_fn unreg =
            (SE_LdrUnregisterDllNotification_fn)GetProcAddress(ntdll, "LdrUnregisterDllNotification");
        if (unreg) unreg(trnsup_dll_cookie);
    }
    trnsup_dll_cookie = NULL;
}

static void wmgl_ensure_vsync_off(HWND glw)
{
    static HWND last_vsync_ok_hwnd;
    int i, view_idx = -1, sr, cur;
    if (!is_wmgl || wmgl_vsync || !r_SwapIntervalEXT || !glw) return;
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].gl_hwnd == glw)
        {
            if (wmgl_views[i].vsync_disabled) return;
            view_idx = i;
            break;
        }
    }
    if (view_idx < 0 && glw == last_vsync_ok_hwnd) return;
    sr = r_SwapIntervalEXT(0);
    cur = r_GetSwapIntervalEXT ? r_GetSwapIntervalEXT() : 0;
    if (perf) { fprintf(stderr, "memdc_gl perf: wglSwapIntervalEXT(0) -> %d (cur=%d)\n", sr, cur); fflush(stderr); }
    if (cur == 0)
    {
        if (view_idx >= 0) wmgl_views[view_idx].vsync_disabled = TRUE;
        else last_vsync_ok_hwnd = glw;
    }
}

/* The caller saves and restores the color buffer and scissor state. */
static void wmgl_clear_to_window_color(void)
{
    COLORREF c = GetSysColor(COLOR_WINDOW);
    r_glDisable(0x0C11 /* GL_SCISSOR_TEST */);
    r_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    r_glClearColor(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
    r_glClear(GL_COLOR_BUFFER_BIT);
}

/* WineMetalGL does not initialize the picture of a new window. On Apple GPUs that shows as magenta when the window is
 * presented before Solid Edge has drawn in it. Fill it once with the window color. */
static void wmgl_fill_new_window(HWND wnd)
{
    static const WCHAR filled[] = L"memdc_gl_filled";
    struct gl_scale_state *st = cur_glstate();
    GLint fbo = 0;
    if (!new_window_fill || (st && st->list_mode) || GetPropW(wnd, filled)) return;
    r_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &fbo);
    if (fbo) return;
    SetPropW(wnd, filled, (HANDLE)1);
    r_glPushAttrib(GL_COLOR_BUFFER_BIT | GL_SCISSOR_BIT);
    wmgl_clear_to_window_color();
    r_glPopAttrib();
    TRACE("New OpenGL window %p filled\n", wnd);
}

BOOL WINAPI wglMakeCurrent(HDC hdc, HGLRC rc)
{
    if (ui_trace.on) ui_trace_gl("wglMakeCurrent", __builtin_return_address(0));
    static int all_hooks_done;
    if (at_process_exit("wglMakeCurrent")) return TRUE;
    if (rc) track_exit_thread();
    if (!all_hooks_done)
    {
        BOOL m = setup_backend_hooks();
        detect_wmgl();
        if (is_wmgl) m = TRUE;
        BOOL h = setup_hud_hooks();
        BOOL j = setup_jview_hook();
        BOOL o = setup_olemenu_fix();
        if (m && h && j && o) all_hooks_done = 1;
    }
    struct memdc *old = current_md(), *md = NULL;
    struct ctx *c;
    BOOL ok;

    if (old) copy_back(old, CB_MAKECURRENT);
    switch_context_begin(hdc, rc);

    if (rc && is_memdc(hdc) && (c = find_ctx(rc)))
    {
        md = find_memdc(hdc, TRUE);
        if (md && md->fmt <= 0) md->fmt = c->md ? c->md->fmt : 0;
        if (!md || !ensure_helper(md)) { set_current_md(NULL); return FALSE; }
        ok = r_MakeCurrent(md->wdc, rc);
        if (ok) switch_context_end(hdc, rc);
        if (ok && is_wmgl) seed_memdc(md);
    }
    else
    {
        ok = r_MakeCurrent(hdc, rc);
        if (ok) switch_context_end(hdc, rc);
        if (!ok && rc) TRACE("wglMakeCurrent(%p, %p) failed\n", hdc, rc);
    }

    set_current_md(ok ? md : NULL);
    if (ok && rc && wmgl_backstage && !wmgl_win_hook)
    {
        ensure_wmgl_win_hook(NULL);
        wmgl_sync_remote_children(NULL, TRUE);
        wmgl_schedule_remote_settle();
    }
    if (ok && rc && !md && is_wmgl)
    {
        HWND glw = hdc ? WindowFromDC(hdc) : NULL;
        detect_wmgl();
        if (glw) wmgl_fill_new_window(glw);
        if (wmgl_backstage && glw) wmgl_register_view(glw, hdc, rc);
        if (glw) wmgl_ensure_vsync_off(glw);
        if (readpix_cache || depth_cache)
        {
            struct gl_scale_state *st = cur_glstate();
            if (st && (st->last_rc != rc || st->last_dc != hdc))
            {
                st->last_rc = rc;
                st->last_dc = hdc;
                st->default_fb_gen = rpix_next_gen();
                st->depth_gen = rpix_next_gen();
                st->back_lineage_gen = 0;
            }
        }
    }
    return ok;
}

BOOL WINAPI wglDeleteContext(HGLRC rc)
{
    int i;
    if (at_process_exit("wglDeleteContext")) return TRUE;
    struct memdc *md = current_md();
    if (md && r_GetCurrentContext() == rc) { copy_back(md, CB_DELETE); set_current_md(NULL); }
    for (i = 0; i < MAX_WMGL_VIEWS; i++)
    {
        if (wmgl_views[i].rc == rc) wmgl_views[i].rc = NULL;
        if (wmgl_views[i].sync_rc == rc) wmgl_views[i].sync_rc = NULL;
    }
    ui_post_forget(rc);
    release_transfer_objects(rc);
    if (readpix_cache) rpix_delete_context(rc);
    if (depth_cache) depth_cache_delete_context(rc);
    remove_ctx(rc);
    forget_rc_state(rc);
    return r_DeleteContext(rc);
}

BOOL WINAPI wglShareLists(HGLRC a, HGLRC b)
{
    if (at_process_exit("wglShareLists")) return TRUE;
    struct ctx *ca = find_ctx(a), *cb = find_ctx(b);
    BOOL ok = r_ShareLists(a, b);
    InterlockedExchange(&glt.names_lost, 1);
    TRACE("wglShareLists(%p%s, %p%s) -> %s\n", a, ca ? " memory DC" : "", b, cb ? " memory DC" : "",
          ok ? "OK" : "FAILED");
    return ok;
}

HDC WINAPI wglGetCurrentDC(void)
{
    struct memdc *md = current_md();
    return md ? md->hdc : r_GetCurrentDC();
}

/* Diagnostics (only with MEMDC_GL_DUMP_RENDERERS=<seconds>): calls render.dll!g_DumpRenderers() at most every N
 * seconds. The function lists all active Solid Edge renderers with their features (Features=[...]) via
 * OutputDebugStringA – visible in the Wine log with WINEDEBUG=+debugstr. Does not change behavior. */
static void renderer_dump(void)
{
    static DWORD intervall_ms = (DWORD)-1, last_tick;
    static void (*dump)(void);
    static BOOL gesucht;
    DWORD now = GetTickCount();
    if (intervall_ms == (DWORD)-1)
    {
        const char *e = getenv("MEMDC_GL_DUMP_RENDERERS");
        intervall_ms = (e && atoi(e) > 0) ? (DWORD)atoi(e) * 1000 : 0;
        last_tick = now;
    }
    if (!intervall_ms || now - last_tick < intervall_ms) return;
    last_tick = now;
    if (!gesucht)
    {
        HMODULE r = GetModuleHandleW(L"render.dll");
        gesucht = TRUE;
        if (r) dump = (void *)GetProcAddress(r, "?g_DumpRenderers@@YAXXZ");
        TRACE("render.dll %p, g_DumpRenderers %p\n", r, dump);
    }
    if (dump) { TRACE("g_DumpRenderers() …\n"); dump(); }
}

static void perf_tick(void)
{
    static DWORD last_tick;
    DWORD now;
    LONG sc, sw, sm, wfs, ds, fl, fi, rpc, rsc, rrc, blc, sdc, sds, sdp;
    LONGLONG spx, sqpc, cbqpc, rpqpc, rgqpc, blqpc, fsqpc, fiqpc, sdqpc;
    LONG cbc[CB_COUNT];
    int i, any = 0;

    if (!perf && !perf_ui) return;
    now = GetTickCount();
    EnterCriticalSection(&lock);
    if (!last_tick) { last_tick = now; LeaveCriticalSection(&lock); return; }
    if (now - last_tick < 1000) { LeaveCriticalSection(&lock); return; }
    last_tick = now;
    sc = InterlockedExchange(&perf_stretch_calls, 0);
    spx = InterlockedExchange64(&perf_stretch_pixels, 0);
    sqpc = InterlockedExchange64(&perf_stretch_qpc, 0);
    cbqpc = InterlockedExchange64(&perf_cb_qpc, 0);
    sw = InterlockedExchange(&perf_swap_win, 0);
    sm = InterlockedExchange(&perf_swap_mem, 0);
    wfs = InterlockedExchange(&perf_wmgl_front_swap, 0);
    ds = InterlockedExchange(&perf_dup_skipped, 0);
    fl = InterlockedExchange(&perf_flush, 0);
    fi = InterlockedExchange(&perf_finish, 0);
    rpc = InterlockedExchange(&perf_readpix_calls, 0);
    rpqpc = InterlockedExchange64(&perf_readpix_qpc, 0);
    rsc = InterlockedExchange(&perf_reg_save_calls, 0);
    rrc = InterlockedExchange(&perf_reg_restore_calls, 0);
    rgqpc = InterlockedExchange64(&perf_reg_qpc, 0);
    blc = InterlockedExchange(&perf_blit_calls, 0);
    blqpc = InterlockedExchange64(&perf_blit_qpc, 0);
    fsqpc = InterlockedExchange64(&perf_wmgl_fswap_qpc, 0);
    fiqpc = InterlockedExchange64(&perf_finish_qpc, 0);
    sdc = InterlockedExchange(&perf_seed_calls, 0);
    sds = InterlockedExchange(&perf_seed_skipped, 0);
    sdp = InterlockedExchange(&perf_seed_partial, 0);
    sdqpc = InterlockedExchange64(&perf_seed_qpc, 0);
    for (i = 0; i < CB_COUNT; i++)
    {
        cbc[i] = InterlockedExchange(&perf_cb_calls[i], 0);
        if (cbc[i]) any = 1;
    }
    LeaveCriticalSection(&lock);

    if (sc || spx || sw || sm || wfs || ds || fl || fi || rpc || rsc || rrc || blc || any)
    {
        double freq = perf_qpc_freq.QuadPart > 0 ? (double)perf_qpc_freq.QuadPart : 1000.0;
        double stretch_ms = (double)sqpc * 1000.0 / freq;
        double cb_ms = (double)cbqpc * 1000.0 / freq;
        double mb = (double)spx * 4.0 / 1e6;
        fprintf(stderr,
                "memdc_gl perf: [%lu] StretchDIBits=%ld (%.2f MB, %.2f ms, dup_skip=%ld) "
                "copy_back=%ld/%ld/%ld/%ld/%ld (%.2f ms) "
                "swap_win=%ld swap_mem=%ld wmgl_front_swap=%ld flush=%ld finish=%ld\n",
                (unsigned long)now, sc, mb, stretch_ms, ds,
                cbc[CB_FLUSH], cbc[CB_FINISH], cbc[CB_SWAP], cbc[CB_MAKECURRENT], cbc[CB_DELETE], cb_ms,
                sw, sm, wfs, fl, fi);
        if (rpc || rsc || rrc || blc || wfs || fi || sdc)
        {
            fprintf(stderr,
                    "memdc_gl perf2: [%lu] readpix=%ld (%.2f ms) reg=%ld/%ld (%.2f ms) "
                    "blit=%ld (%.2f ms) fswap=%ld (%.2f ms) finish=%ld (%.2f ms) seed=%ld/skip=%ld/part=%ld (%.2f ms)\n",
                    (unsigned long)now, rpc, (double)rpqpc * 1000.0 / freq,
                    rsc, rrc, (double)rgqpc * 1000.0 / freq,
                    blc, (double)blqpc * 1000.0 / freq,
                    wfs, (double)fsqpc * 1000.0 / freq,
                    fi, (double)fiqpc * 1000.0 / freq,
                    sdc, sds, sdp, (double)sdqpc * 1000.0 / freq);
        }
        {
            LONG rh = InterlockedExchange(&perf_rpix_hit, 0);
            LONG rm = InterlockedExchange(&perf_rpix_miss, 0);
            LONGLONG rhq = InterlockedExchange64(&perf_rpix_hit_qpc, 0);
            LONG wt = InterlockedExchange(&perf_wev_total, 0);
            LONG ws = InterlockedExchange(&perf_wev_skip, 0);
            LONG cr = InterlockedExchange(&perf_cover_runs, 0);
            LONGLONG cq = InterlockedExchange64(&perf_cover_qpc, 0);
            LONG rs = InterlockedExchange(&perf_remote_scans, 0);
            LONG lc = InterlockedExchange(&perf_layered_calls, 0);
            LONG ls = InterlockedExchange(&perf_layered_snapped, 0);
            LONG ef = InterlockedExchange(&perf_exstyle_flips, 0);
            LONG gh = InterlockedExchange(&perf_gsp_hits, 0);
            LONG gm = InterlockedExchange(&perf_gsp_misses, 0);
            LONG hf = InterlockedExchange(&perf_hilite_fast, 0);
            LONG hr = InterlockedExchange(&perf_hilite_reuse, 0);
            LONG dp = InterlockedExchange(&perf_drawpix_fast, 0);
            LONG dh = InterlockedExchange(&perf_depth_hit, 0);
            LONG dm = InterlockedExchange(&perf_depth_miss, 0);
            LONG xp = InterlockedExchange(&perf_xtp_prev, 0);
            LONG rkh = InterlockedExchange(&perf_rkey_hit, 0);
            LONG rkm = InterlockedExchange(&perf_rkey_real, 0);
            LONG fm = InterlockedExchange(&perf_front_msg, 0);
            LONG ft = InterlockedExchange(&perf_front_timer, 0);
            LONGLONG fw = InterlockedExchange64(&perf_front_wait_qpc, 0);
            LONGLONG fx = InterlockedExchange64(&perf_front_wait_max, 0);
            if (rh || rm || wt || cr || rs || lc || gh || gm || hf || hr || dp || dh || dm || xp || rkh || rkm)
            {
                fprintf(stderr,
                        "memdc_gl perf3: [%lu] rpix_cache=%ld/%ld (hit %.2f ms) wev=%ld/skip=%ld "
                        "cover=%ld (%.2f ms) remote_scan=%ld layered=%ld/snap=%ld/flip=%ld rpix_mem=%d/%.1fMB "
                        "gsp=%ld/%ld hilite=%ld/reuse=%ld drawpix=%ld depth_rp=%ld/%ld xtp_prev=%ld rkey=%ld/%ld\n",
                        (unsigned long)now, rh, rm, (double)rhq * 1000.0 / freq,
                        wt, ws, cr, (double)cq * 1000.0 / freq, rs, lc, ls, ef,
                        rpix_used_slots, (double)rpix_total_bytes / (1024.0 * 1024.0),
                        gh, gm, hf, hr, dp, dh, dm, xp, rkh, rkm);
            }
            if (fm || ft)
                fprintf(stderr, "memdc_gl perf4: [%lu] delayed_front msg=%ld timer=%ld (wait avg %.1f ms, max %.1f ms)\n",
                        (unsigned long)now, fm, ft, (double)fw * 1000.0 / freq / (fm + ft), (double)fx * 1000.0 / freq);
            if (ui_idle.updates || ui_idle.quieted || ui_idle.skipped_peeks)
                fprintf(stderr, "memdc_gl perf5: [%lu] button_refresh=%ld (%.1f ms, %ld windows) no_refresh_for=%ld late=%ld "
                        "skipped_peeks=%ld\n", (unsigned long)now, InterlockedExchange(&ui_idle.updates, 0),
                        (double)InterlockedExchange64(&ui_idle.update_time, 0) * 1000.0 / freq,
                        InterlockedExchange(&ui_idle.windows, 0), InterlockedExchange(&ui_idle.quieted, 0),
                        InterlockedExchange(&ui_idle.late, 0), InterlockedExchange(&ui_idle.skipped_peeks, 0));
        }
        fflush(stderr);
    }
}

/* With vsync off, a WineMetalGL present exchanges the window's picture with one of three spare textures. Those start
 * unwritten, which Apple GPUs show as magenta. Solid Edge expects the picture to stay: after opening a part it presents
 * again without drawing. So the first presents at each window size put the picture back. Later presents do not, to
 * save the two copies: by then Solid Edge draws each frame. */
static BOOL wmgl_keep_frame(HWND wnd, int *w, int *h)
{
    static const WCHAR prop[] = L"memdc_gl_kept";   /* width, height and number of presents, 16 bits each */
    struct gl_scale_state *st = cur_glstate();
    ULONG_PTR seen, size;
    RECT rc;
    if (!keep_frames || !is_wmgl || wmgl_vsync || !wnd || (st && st->list_mode)) return FALSE;
    if (!GetClientRect(wnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return FALSE;
    *w = rc.right;
    *h = rc.bottom;
    size = (ULONG_PTR)(rc.right & 0xffff) << 32 | (ULONG_PTR)(rc.bottom & 0xffff) << 16;
    seen = (ULONG_PTR)GetPropW(wnd, prop);
    if ((seen & ~(ULONG_PTR)0xffff) != size) seen = size;
    if ((int)(seen & 0xffff) >= keep_frames) return FALSE;
    SetPropW(wnd, prop, (HANDLE)(seen + 1));
    return TRUE;
}

static BOOL wmgl_swap(HDC dc)
{
    GLint draw_fbo = 0, read_fbo = 0, old_tex = 0, samples = 0;
    GLuint tex = 0, fbo = 0;
    int w, h;
    BOOL ret;
    if (!r_GetCurrentDC || r_GetCurrentDC() != dc || !wmgl_keep_frame(WindowFromDC(dc), &w, &h) || !xfer_ready())
        return r_SwapBuffers(dc);
    r_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_, &draw_fbo);
    r_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_, &read_fbo);
    if (draw_fbo) xf.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, 0);
    if (read_fbo) xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, 0);
    r_glGetIntegerv(0x80A9 /* GL_SAMPLES */, &samples);
    if (samples <= 1)   /* an anti-aliased window keeps its own buffer in a present */
    {
        r_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
        xf.GenTextures(1, &tex);
        r_glBindTexture(GL_TEXTURE_2D, tex);
        r_glCopyTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, 0, 0, w, h, 0);
        r_glBindTexture(GL_TEXTURE_2D, old_tex);
    }
    ret = r_SwapBuffers(dc);
    if (tex)
    {
        r_glPushAttrib(GL_COLOR_BUFFER_BIT | GL_SCISSOR_BIT);
        wmgl_clear_to_window_color();   /* the present may have changed the size */
        xf.GenFramebuffers(1, &fbo);
        xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, fbo);
        xf.FramebufferTexture2D(GL_READ_FRAMEBUFFER_, 0x8CE0 /* GL_COLOR_ATTACHMENT0 */, GL_TEXTURE_2D, tex, 0);
        if (xf.CheckFramebufferStatus(GL_READ_FRAMEBUFFER_) == 0x8CD5 /* GL_FRAMEBUFFER_COMPLETE */)
            xf.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        r_glPopAttrib();
        xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, read_fbo);
        xf.DeleteFramebuffers(1, &fbo);
        xf.DeleteTextures(1, &tex);
    }
    else if (read_fbo) xf.BindFramebuffer(GL_READ_FRAMEBUFFER_, read_fbo);
    if (draw_fbo) xf.BindFramebuffer(GL_DRAW_FRAMEBUFFER_, draw_fbo);
    return ret;
}

static LARGE_INTEGER last_wmgl_swap;
static BOOL trace_swap(HDC dc)
{
    BOOL ret;
    window_depth_save(dc);
    ret = wmgl_swap(dc);
    if (ui_trace.on) ui_trace_present();
    return ret;
}

static UINT_PTR wmgl_front_timer_id;
static HDC wmgl_pending_dc;
static LARGE_INTEGER wmgl_pending_since;

static void wmgl_cancel_front_timer(void)
{
    if (wmgl_front_timer_id)
    {
        KillTimer(NULL, wmgl_front_timer_id);
        wmgl_front_timer_id = 0;
    }
    wmgl_pending_dc = NULL;
}

static void wmgl_flush_pending_front(void)
{
    wmgl_cancel_front_timer();
    if (front_dirty)
    {
        HDC dc = r_GetCurrentDC ? r_GetCurrentDC() : NULL;
        front_dirty = FALSE;
        if (dc)
        {
            trace_swap(dc);
            QueryPerformanceCounter(&last_wmgl_swap);
        }
    }
}

/* Before wglMakeCurrent: keep the old context's state, and show a front-buffer flush that was only delayed. */
static void switch_context_begin(HDC hdc, HGLRC rc)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *old = st ? st->rcs : NULL;
    if (!old || (old->rc == rc && old->dc == hdc)) return;
    if (is_wmgl)
    {
        if (front_dirty && wmgl_pending_dc) wmgl_flush_pending_front();
        else wmgl_cancel_front_timer();
    }
    old->draw_buffer = current_draw_buffer;
    old->front_dirty = front_dirty;
    old->draw_fbo = st->draw_fbo;
    old->read_fbo = st->read_fbo;
    old->pending_stencil_valid = FALSE;
    st->rcs = NULL;
    st->draw_fbo = st->read_fbo = 0;
    st->dirty_draw_fbo = 0;
    st->list_mode = 0;
    front_dirty = FALSE;
    current_draw_buffer = 0x0405;
}

/* After a successful wglMakeCurrent: load the new context's state. */
static void switch_context_end(HDC hdc, HGLRC rc)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state *s;
    if (!st || !rc || (st->rcs && st->rcs->rc == rc && st->rcs->dc == hdc)) return;
    EnterCriticalSection(&lock);
    for (s = rc_states; s; s = s->next) if (s->rc == rc) break;
    LeaveCriticalSection(&lock);
    if (!s)
    {
        GLint db = 0x0405;
        if (!(s = calloc(1, sizeof(*s)))) return;
        r_glGetIntegerv(GL_DRAW_BUFFER, &db);
        s->rc = rc;
        s->dc = hdc;
        s->draw_buffer = db ? (GLenum)db : 0x0405;
        s->read_buffer = 0x0405;
        s->state_valid = FALSE;
        EnterCriticalSection(&lock);
        s->next = rc_states;
        rc_states = s;
        LeaveCriticalSection(&lock);
    }
    current_draw_buffer = s->draw_buffer;
    front_dirty = s->front_dirty && s->dc == hdc;
    st->draw_fbo = s->draw_fbo;
    st->read_fbo = s->read_fbo;
    st->dirty_draw_fbo = 0;
    s->front_dirty = FALSE;
    s->dc = hdc;
    st->rcs = s;
}

/* Contexts that share lists also share textures and buffers, so a deleted context's transfer objects would stay
 * (16 MB and more for a Draft window) as long as any context of the group exists. */
static void release_transfer_objects(HGLRC rc)
{
    struct rc_state *s;
    struct ctx *c;
    HGLRC old_rc = r_GetCurrentContext();
    HDC old_dc = r_GetCurrentDC(), dc = NULL;

    EnterCriticalSection(&lock);
    for (s = rc_states; s; s = s->next) if (s->rc == rc) break;
    LeaveCriticalSection(&lock);
    if (!s || !(s->seed_tex || s->read_pbo || s->hilite_stencil_fbo || s->hilite_stencil_tex ||
                s->hilite_dst_fbo || s->hilite_vao || s->hilite_prog ||
                s->drawpix_tex || s->drawpix_vao || s->drawpix_prog || s->kept_depth)) return;
    if (old_rc != rc)
    {
        if ((c = find_ctx(rc)) && c->md) dc = c->md->wdc;
        if (!dc || !r_MakeCurrent(dc, rc)) return;
    }
    if (s->kept_depth) window_depth_free(s);
    if (s->seed_fbo) xf.DeleteFramebuffers(1, &s->seed_fbo);
    if (s->seed_tex) xf.DeleteTextures(1, &s->seed_tex);
    if (s->read_pbo) xf.DeleteBuffers(1, &s->read_pbo);
    if (s->hilite_stencil_fbo && hgl.DeleteFramebuffers) hgl.DeleteFramebuffers(1, &s->hilite_stencil_fbo);
    if (s->hilite_dst_fbo && hgl.DeleteFramebuffers) hgl.DeleteFramebuffers(1, &s->hilite_dst_fbo);
    if (s->hilite_stencil_tex && hgl.DeleteTextures) hgl.DeleteTextures(1, &s->hilite_stencil_tex);
    if (s->hilite_vao && hgl.DeleteVertexArrays) hgl.DeleteVertexArrays(1, &s->hilite_vao);
    if (s->hilite_prog && hgl.DeleteProgram) hgl.DeleteProgram(s->hilite_prog);
    if (s->drawpix_tex && hgl.DeleteTextures) hgl.DeleteTextures(1, &s->drawpix_tex);
    if (s->drawpix_vao && hgl.DeleteVertexArrays) hgl.DeleteVertexArrays(1, &s->drawpix_vao);
    if (s->drawpix_prog && hgl.DeleteProgram) hgl.DeleteProgram(s->drawpix_prog);
    s->seed_fbo = s->seed_tex = s->read_pbo = 0;
    s->seed_w = s->seed_h = 0;
    s->read_pbo_size = 0;
    s->hilite_stencil_fbo = s->hilite_stencil_tex = s->hilite_dst_fbo = s->hilite_dst_tex = 0;
    s->hilite_vao = s->hilite_prog = 0;
    s->hilite_w = s->hilite_h = 0;
    s->hilite_init_done = FALSE;
    s->pending_stencil_valid = FALSE;
    s->drawpix_tex = s->drawpix_vao = s->drawpix_prog = 0;
    s->drawpix_w = s->drawpix_h = 0;
    s->drawpix_init_done = FALSE;
    if (old_rc != rc) r_MakeCurrent(old_rc ? old_dc : NULL, old_rc);
}

static void forget_rc_state(HGLRC rc)
{
    struct gl_scale_state *st = cur_glstate();
    struct rc_state **p, *s;
    EnterCriticalSection(&lock);
    for (p = &rc_states; (s = *p); p = &s->next)
        if (s->rc == rc) { *p = s->next; break; }
    LeaveCriticalSection(&lock);
    if (!s) return;
    if (st && st->rcs == s)
    {
        wmgl_cancel_front_timer();
        st->rcs = NULL;
        st->draw_fbo = st->read_fbo = 0;
        st->dirty_draw_fbo = 0;
        front_dirty = FALSE;
        current_draw_buffer = 0x0405;
    }
    free(s->kept_depth);
    free(s);
}

/* Show a front-buffer flush that wmgl_present_or_flush put off. FALSE if there is none for the current context. */
static BOOL wmgl_show_delayed_front(volatile LONG *perf_count)
{
    HDC dc = wmgl_pending_dc;
    LARGE_INTEGER t0, t1;

    if (process_exiting() || !front_dirty || !dc || !WindowFromDC(dc) || !drawing_to_front() ||
        !r_GetCurrentDC || r_GetCurrentDC() != dc)
        return FALSE;
    wmgl_pending_dc = NULL;
    front_dirty = FALSE;
    QueryPerformanceCounter(&last_wmgl_swap);
    if (perf)
    {
        LONGLONG wait = last_wmgl_swap.QuadPart - wmgl_pending_since.QuadPart;
        InterlockedIncrement(perf_count);
        InterlockedExchangeAdd64(&perf_front_wait_qpc, wait);
        if (wait > perf_front_wait_max) InterlockedExchange64(&perf_front_wait_max, wait);
        InterlockedIncrement(&perf_wmgl_front_swap);
        QueryPerformanceCounter(&t0);
        trace_swap(dc);
        QueryPerformanceCounter(&t1);
        InterlockedExchangeAdd64(&perf_wmgl_fswap_qpc, t1.QuadPart - t0.QuadPart);
    }
    else
        trace_swap(dc);
    return TRUE;
}

static void CALLBACK wmgl_front_flush_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)hwnd; (void)msg; (void)time;
    KillTimer(NULL, id);
    if (wmgl_front_timer_id == id) wmgl_front_timer_id = 0;
    if (!wmgl_show_delayed_front(&perf_front_timer)) wmgl_pending_dc = NULL;
}

/* After each message: show what it drew into the front buffer but could not present yet.
 * On a hover, Solid Edge first restores the picture without the old highlight and flushes, then draws the new one and
 * flushes again. The second flush comes within wmgl_coalesce_ms and was left to the timer. WM_TIMER
 * is only delivered when nothing else waits, so a highlight came at least 10 ms late, and while the mouse kept moving
 * over a model that takes longer to search than the mouse needs for its next step, it came when the mouse stopped.
 * The timer stays armed for drawing outside of a message. MEMDC_GL_EARLY_PRESENT=0 leaves everything to it again. */
static void wmgl_message_done(void)
{
    static LARGE_INTEGER last;
    LARGE_INTEGER now;

    if (!early_present || !wmgl_pending_dc) return;
    /* at most 250 a second; the next message or the timer takes the rest */
    QueryPerformanceCounter(&now);
    if (last.QuadPart && (now.QuadPart - last.QuadPart) * 1000 < 4 * perf_qpc_freq.QuadPart) return;
    if (wmgl_show_delayed_front(&perf_front_msg)) last = now;
}

BOOL WINAPI wglSwapBuffers(HDC hdc)
{
    if (at_process_exit("wglSwapBuffers")) return TRUE;
    counters[C_SWAP]++;
    log_summary();
    renderer_dump();
    static unsigned n;
    struct memdc *md;
    BOOL mem = is_memdc(hdc);
    if (LOG_OFTEN(n)) TRACE("SwapBuffers #%u (%s DC %p)\n", n, mem ? "memory" : "window", hdc);
    if (perf)
    {
        if (mem) InterlockedIncrement(&perf_swap_mem);
        else InterlockedIncrement(&perf_swap_win);
        perf_tick();
    }
    if (mem)
    {
        if ((md = current_md()) && md->hdc == hdc) { r_glFinish(); copy_back(md, CB_SWAP); }
        return TRUE;
    }
    if (is_wmgl)
    {
        HWND glw = WindowFromDC(hdc);
        if (glw) wmgl_ensure_vsync_off(glw);
        if (wmgl_backstage) wmgl_reconcile_active_hwnd(glw);
        wmgl_cancel_front_timer();
        front_dirty = FALSE;
        QueryPerformanceCounter(&last_wmgl_swap);
    }
    rpix_invalidate_default_fb();
    depth_mark_dirty(TRUE, 0);
    return trace_swap(hdc);
}

static void wmgl_present_or_flush(BOOL want_finish)
{
    if (drawing_to_front())
    {
        if (front_dirty)
        {
            HDC dc = r_GetCurrentDC ? r_GetCurrentDC() : NULL;
            HWND glw = dc ? WindowFromDC(dc) : NULL;
            if (glw) wmgl_ensure_vsync_off(glw);
            if (dc && wmgl_coalesce && perf_qpc_freq.QuadPart > 0)
            {
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                if (last_wmgl_swap.QuadPart &&
                    (now.QuadPart - last_wmgl_swap.QuadPart) * 1000 < (LONGLONG)wmgl_coalesce_ms * perf_qpc_freq.QuadPart)
                {
                    if (!wmgl_pending_dc) wmgl_pending_since = now;
                    wmgl_pending_dc = dc;
                    if (!wmgl_front_timer_id)
                        wmgl_front_timer_id = SetTimer(NULL, 0, (UINT)wmgl_coalesce_ms, wmgl_front_flush_timer);
                    return;
                }
                last_wmgl_swap = now;
            }
            front_dirty = FALSE;
            if (wmgl_front_timer_id)
            {
                KillTimer(NULL, wmgl_front_timer_id);
                wmgl_front_timer_id = 0;
            }
            if (dc)
            {
                if (wmgl_backstage) wmgl_reconcile_active_hwnd(WindowFromDC(dc));   /* as wglSwapBuffers does */
                if (perf)
                {
                    LARGE_INTEGER t0, t1;
                    InterlockedIncrement(&perf_wmgl_front_swap);
                    QueryPerformanceCounter(&t0);
                    trace_swap(dc);
                    QueryPerformanceCounter(&t1);
                    InterlockedExchangeAdd64(&perf_wmgl_fswap_qpc, t1.QuadPart - t0.QuadPart);
                }
                else
                    trace_swap(dc);
            }
            else r_glFlush();
            if (want_finish && !fast_finish) r_glFinish();
            return;
        }
        /* Avoid redundant drawsToFrontBuffer() swaps in WineMetalGL when FRONT was not dirtied. */
        if (fast_finish) return;
        if (want_finish)
        {
            r_glDrawBuffer(0x0405);
            r_glFinish();
            r_glDrawBuffer(current_draw_buffer);
        }
        return;
    }
    front_dirty = FALSE;
    if (want_finish && !fast_finish) r_glFinish();
    else r_glFlush();
}

void APIENTRY glFlush(void)
{
    if (ui_trace.on) ui_trace_gl("glFlush", __builtin_return_address(0));
    struct memdc *md;
    if (at_process_exit("glFlush")) return;
    if (perf) { InterlockedIncrement(&perf_flush); perf_tick(); }
    if (debug)
    {
        static unsigned n;
        counters[C_FLUSH]++;
        log_summary();
        renderer_dump();
        md = current_md();
        if (LOG_OFTEN(n) || drawing_to_front())
            TRACE("glFlush #%u (%s, draw buffer %s%s)\n", n, md ? "memory DC" : "window",
                  buffer_name(current_draw_buffer), front_dirty ? ", FRONT modified" : "");
    }
    else
        md = current_md();
    if (!md && is_wmgl)
    {
        wmgl_present_or_flush(FALSE);
        return;
    }
    front_dirty = FALSE;
    r_glFlush();
    if (md && (!lazy_memdc || ((LONGLONG)md->w * (LONGLONG)md->h < 131072)))
        copy_back(md, CB_FLUSH);
}

void APIENTRY glFinish(void)
{
    if (ui_trace.on) ui_trace_gl("glFinish", __builtin_return_address(0));
    struct memdc *md;
    LARGE_INTEGER t0, t1;
    if (at_process_exit("glFinish")) return;
    if (perf) { InterlockedIncrement(&perf_finish); perf_tick(); QueryPerformanceCounter(&t0); }
    if (debug)
    {
        static unsigned n;
        counters[C_FINISH]++;
        log_summary();
        renderer_dump();
        md = current_md();
        if (LOG_OFTEN(n) || drawing_to_front())
            TRACE("glFinish #%u (%s, draw buffer %s%s)\n", n, md ? "memory DC" : "window",
                  buffer_name(current_draw_buffer), front_dirty ? ", FRONT modified" : "");
    }
    else
        md = current_md();
    if (skip_back_finish && !md && !drawing_to_front())
        goto done_perf;
    if (!md && is_wmgl)
    {
        wmgl_present_or_flush(TRUE);
        goto done_perf;
    }
    front_dirty = FALSE;
    if (fast_finish && !md)
    {
        r_glFlush();
        goto done_perf;
    }
    if (md && is_wmgl && lazy_memdc)
    {
        copy_back(md, CB_FINISH);
        goto done_perf;
    }
    r_glFinish();
    if (md) copy_back(md, CB_FINISH);
done_perf:
    if (perf)
    {
        QueryPerformanceCounter(&t1);
        InterlockedExchangeAdd64(&perf_finish_qpc, t1.QuadPart - t0.QuadPart);
    }
}

/* Optional: spoof vendor strings. Solid Edge (Visual.dll) classifies the driver by the prefix of
 * GL_VENDOR (NVIDIA/ATI/AMD/INTEL/VMWARE/MICROSOFT) and enables rendering paths (backing store / buffer regions,
 * highlights, view cube) accordingly. Non-vendor backends (e.g. WineMetalGL) report other strings.
 * MEMDC_GL_VENDOR / MEMDC_GL_RENDERER override the strings (default: off). */
static const char *vorgetaeuscht(GLenum what)
{
    static const char *vendor, *renderer;
    static int geladen;
    if (!geladen)
    {
        vendor = getenv("MEMDC_GL_VENDOR");
        renderer = getenv("MEMDC_GL_RENDERER");
        if (vendor && !*vendor) vendor = NULL;
        if (renderer && !*renderer) renderer = NULL;
        geladen = 1;
    }
    if (what == GL_VENDOR) return vendor;
    if (what == GL_RENDERER) return renderer;
    return NULL;
}

const GLubyte *APIENTRY glGetString(GLenum what)
{
    const GLubyte *s = r_glGetString(what);
    const char *ersatz = vorgetaeuscht(what);
    if (ersatz && s)
    {
        char key[48];
        snprintf(key, sizeof(key), "vorgetaeuscht:%#x", what);
        if (erstes_mal(key)) TRACE("glGetString(%#x): \"%s\" -> spoofed \"%s\"\n", what, (const char *)s, ersatz);
        return (const GLubyte *)ersatz;
    }
    char key[32];
    snprintf(key, sizeof(key), "glGetString:%#x", what);
    if (erstes_mal(key))
    {
        if (what == GL_EXTENSIONS) TRACE("glGetString(GL_EXTENSIONS) -> %u chars: %s\n", s ? (unsigned)strlen((const char *)s) : 0, s ? (const char *)s : "(NULL)");
        else TRACE("glGetString(%#x) -> %s\n", what, s ? (const char *)s : "(NULL)");
    }
    if (what == GL_EXTENSIONS && s && br_ready()) return gl_extensions_with_ktx(s);
    return s;
}

HGLRC WINAPI wglCreateLayerContext(HDC hdc, int layer)
{
    HGLRC rc = (layer == 0 && is_memdc(hdc)) ? wglCreateContext(hdc) : r_CreateLayerContext(hdc, layer);
    TRACE("wglCreateLayerContext(%p, layer %d) -> %p\n", hdc, layer, rc);
    return rc;
}

BOOL WINAPI wglDescribeLayerPlane(HDC hdc, int fmt, int layer, UINT size, LAYERPLANEDESCRIPTOR *lpd)
{
    BOOL ok = r_DescribeLayerPlane(hdc, fmt, layer, size, lpd);
    static unsigned n;
    if (LOG_OFTEN(n)) TRACE("wglDescribeLayerPlane(%p, format %d, layer %d) -> %d\n", hdc, fmt, layer, ok);
    return ok;
}

BOOL WINAPI wglSwapLayerBuffers(HDC hdc, UINT planes)
{
    static unsigned n;
    BOOL ok;
    if (at_process_exit("wglSwapLayerBuffers")) return TRUE;
    if (is_memdc(hdc) && (planes & 1)) { wglSwapBuffers(hdc); ok = TRUE; }
    else ok = r_SwapLayerBuffers(hdc, planes);
    if (LOG_OFTEN(n)) TRACE("wglSwapLayerBuffers #%u (%p, planes %#x) -> %d\n", n, hdc, planes, ok);
    return ok;
}

BOOL WINAPI wglRealizeLayerPalette(HDC hdc, int layer, BOOL realize)
{
    BOOL ok = r_RealizeLayerPalette(hdc, layer, realize);
    TRACE("wglRealizeLayerPalette(%p, layer %d) -> %d\n", hdc, layer, ok);
    return ok;
}

int WINAPI wglSetLayerPaletteEntries(HDC hdc, int layer, int start, int count, const COLORREF *cr)
{
    int r = r_SetLayerPaletteEntries(hdc, layer, start, count, cr);
    TRACE("wglSetLayerPaletteEntries(%p, layer %d, %d entries) -> %d\n", hdc, layer, count, r);
    return r;
}

int WINAPI wglGetLayerPaletteEntries(HDC hdc, int layer, int start, int count, COLORREF *cr)
{
    int r = r_GetLayerPaletteEntries(hdc, layer, start, count, cr);
    TRACE("wglGetLayerPaletteEntries(%p, layer %d) -> %d\n", hdc, layer, r);
    return r;
}

/* ---- FBO / Renderbuffer scaling wrappers for wglGetProcAddress ---- */
static void (APIENTRY *r_BindFB[3])(GLenum, GLuint);
static void (APIENTRY *r_DelFB[3])(GLsizei, const GLuint *);
static void (APIENTRY *r_BindRB[3])(GLenum, GLuint);
static void (APIENTRY *r_DelRB[3])(GLsizei, const GLuint *);
static void (APIENTRY *r_RBStorage[3])(GLenum, GLenum, GLsizei, GLsizei);
static void (APIENTRY *r_RBStorageMS[3])(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
static void (APIENTRY *r_FBRB[3])(GLenum, GLenum, GLenum, GLuint);
static void (APIENTRY *r_FBTex2D[3])(GLenum, GLenum, GLenum, GLuint, GLint);

static void sync_vp_sc_on_fb_change(struct gl_scale_state *st, BOOL was_scaled)
{
    BOOL now_scaled = fbo_is_scaled(st->draw_fbo);
    if (was_scaled == now_scaled) return;
    if (st->has_vp)
    {
        if (now_scaled)
        {
            GLint sx, sy; GLsizei sw, sh;
            apply_scaled_rect(st->app_vp[0], st->app_vp[1], st->app_vp[2], st->app_vp[3], 1, &sx, &sy, &sw, &sh);
            r_glViewport(sx, sy, sw, sh);
        }
        else
            r_glViewport(st->app_vp[0], st->app_vp[1], st->app_vp[2], st->app_vp[3]);
    }
    if (st->has_sc)
    {
        if (now_scaled)
        {
            GLint sx, sy; GLsizei sw, sh;
            apply_scaled_rect(st->app_sc[0], st->app_sc[1], st->app_sc[2], st->app_sc[3], 0, &sx, &sy, &sw, &sh);
            r_glScissor(sx, sy, sw, sh);
        }
        else
            r_glScissor(st->app_sc[0], st->app_sc[1], st->app_sc[2], st->app_sc[3]);
    }
}

static void handle_bind_fb(int v, GLenum target, GLuint fb)
{
    if (vp_scale_half || readpix_cache || fast_bufregion || fast_hilite || depth_cache)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st)
        {
            BOOL was = vp_scale_half ? fbo_is_scaled(st->draw_fbo) : FALSE;
            if (target == GL_FRAMEBUFFER_ || target == 0x8CA9 /* GL_DRAW_FRAMEBUFFER */)
            {
                if (st->draw_fbo != fb)
                {
                    st->dirty_draw_fbo = 0;
                    depth_mark_dirty(TRUE, 0);
                }
                st->draw_fbo = fb;
            }
            if (target == GL_FRAMEBUFFER_ || target == GL_READ_FRAMEBUFFER_)
            {
                if (st->read_fbo != fb)
                    depth_mark_dirty(TRUE, 0);
                st->read_fbo = fb;
            }
            r_BindFB[v](target, fb);
            if (vp_scale_half) sync_vp_sc_on_fb_change(st, was);
            return;
        }
    }
    r_BindFB[v](target, fb);
}

static void handle_del_fb(int v, GLsizei n, const GLuint *fbs)
{
    if ((vp_scale_half || readpix_cache || fast_bufregion || fast_hilite || depth_cache) && fbs)
    {
        HGLRC cur_rc = r_GetCurrentContext ? r_GetCurrentContext() : NULL;
        struct gl_scale_state *st = cur_glstate();
        GLsizei i;
        for (i = 0; i < n; i++)
        {
            if (vp_scale_half) id_set_set(&fbo_scaled, fbs[i], FALSE);
            if (readpix_cache) rpix_delete_fbo(cur_rc, fbs[i]);
            if (st && st->draw_fbo == fbs[i]) { st->draw_fbo = 0; depth_mark_dirty(TRUE, 0); }
            if (st && st->read_fbo == fbs[i]) { st->read_fbo = 0; depth_mark_dirty(TRUE, 0); }
        }
    }
    r_DelFB[v](n, fbs);
}

static void handle_bind_rb(int v, GLenum target, GLuint rb)
{
    if (vp_scale_half && target == GL_RENDERBUFFER_)
    {
        struct gl_scale_state *st = cur_glstate();
        if (st) st->cur_rb = rb;
    }
    r_BindRB[v](target, rb);
}

static void handle_del_rb(int v, GLsizei n, const GLuint *rbs)
{
    if (vp_scale_half && rbs)
    {
        GLsizei i;
        for (i = 0; i < n; i++) id_set_set(&rb_scaled, rbs[i], FALSE);
    }
    r_DelRB[v](n, rbs);
}

static void handle_rb_storage(int v, GLenum target, GLenum ifmt, GLsizei w, GLsizei h)
{
    if (is_scaled_ctx() && target == GL_RENDERBUFFER_)
    {
        struct gl_scale_state *st = cur_glstate();
        if (matches_viewport_size(st, w, h))
        {
            w = (w + 1) >> 1;
            h = (h + 1) >> 1;
            if (st && st->cur_rb) id_set_set(&rb_scaled, st->cur_rb, TRUE);
        }
        else if (st && st->cur_rb)
            id_set_set(&rb_scaled, st->cur_rb, FALSE);
    }
    r_RBStorage[v](target, ifmt, w, h);
}

/* Solid Edge takes the sample count from the display style (up to 8) and never asks for the limit. Apple GPUs may stop
 * at 4: the call then fails, the framebuffer stays incomplete, and the preview is saved from memory that was never
 * drawn to (magenta). */
static GLsizei clamp_samples(GLsizei samples)
{
    GLint max = 0;
    if (!samples_fix || samples <= 1) return samples;
    r_glGetIntegerv(0x8D57 /* GL_MAX_SAMPLES */, &max);
    if (max < 1 || samples <= max) return samples;
    TRACE("glRenderbufferStorageMultisample: %d samples asked, %d possible\n", samples, max);
    return max;
}

static void handle_rb_storage_ms(int v, GLenum target, GLsizei samples, GLenum ifmt, GLsizei w, GLsizei h)
{
    samples = clamp_samples(samples);
    if (is_scaled_ctx() && target == GL_RENDERBUFFER_)
    {
        struct gl_scale_state *st = cur_glstate();
        if (matches_viewport_size(st, w, h))
        {
            w = (w + 1) >> 1;
            h = (h + 1) >> 1;
            if (st && st->cur_rb) id_set_set(&rb_scaled, st->cur_rb, TRUE);
        }
        else if (st && st->cur_rb)
            id_set_set(&rb_scaled, st->cur_rb, FALSE);
    }
    r_RBStorageMS[v](target, samples, ifmt, w, h);
}

static void handle_fb_rb(int v, GLenum target, GLenum att, GLenum rbtarget, GLuint rb)
{
    r_FBRB[v](target, att, rbtarget, rb);
    if (readpix_cache || depth_cache)
    {
        struct gl_scale_state *st = cur_glstate();
        GLuint fb = st ? ((target == GL_READ_FRAMEBUFFER_) ? st->read_fbo : st->draw_fbo) : 0;
        if (fb && readpix_cache) rpix_invalidate_fbo(r_GetCurrentContext ? r_GetCurrentContext() : NULL, fb);
        depth_mark_dirty(TRUE, 0);
    }
    if (is_scaled_ctx() && rb)
    {
        struct gl_scale_state *st = cur_glstate();
        GLuint fb = st ? ((target == GL_READ_FRAMEBUFFER_) ? st->read_fbo : st->draw_fbo) : 0;
        if (fb && id_set_has(&rb_scaled, rb))
        {
            BOOL was = st ? fbo_is_scaled(st->draw_fbo) : FALSE;
            id_set_set(&fbo_scaled, fb, TRUE);
            if (st) sync_vp_sc_on_fb_change(st, was);
        }
    }
}

static void handle_fb_tex2d(int v, GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level)
{
    r_FBTex2D[v](target, att, textarget, tex, level);
    if (readpix_cache || depth_cache)
    {
        struct gl_scale_state *st = cur_glstate();
        GLuint fb = st ? ((target == GL_READ_FRAMEBUFFER_) ? st->read_fbo : st->draw_fbo) : 0;
        if (fb && readpix_cache) rpix_record_fbo_tex(r_GetCurrentContext ? r_GetCurrentContext() : NULL, fb, tex);
        depth_mark_dirty(TRUE, 0);
    }
    if (is_scaled_ctx() && tex)
    {
        struct gl_scale_state *st = cur_glstate();
        GLuint fb = st ? ((target == GL_READ_FRAMEBUFFER_) ? st->read_fbo : st->draw_fbo) : 0;
        if (fb && id_set_has(&tex_scaled, tex))
        {
            BOOL was = st ? fbo_is_scaled(st->draw_fbo) : FALSE;
            id_set_set(&fbo_scaled, fb, TRUE);
            if (st) sync_vp_sc_on_fb_change(st, was);
        }
    }
}

#define DEF_FBO_WRAPPERS(V, SFX) \
static void APIENTRY w_BindFB##SFX(GLenum t, GLuint fb) { handle_bind_fb(V, t, fb); } \
static void APIENTRY w_DelFB##SFX(GLsizei n, const GLuint *p) { handle_del_fb(V, n, p); } \
static void APIENTRY w_BindRB##SFX(GLenum t, GLuint rb) { handle_bind_rb(V, t, rb); } \
static void APIENTRY w_DelRB##SFX(GLsizei n, const GLuint *p) { handle_del_rb(V, n, p); } \
static void APIENTRY w_RBStorage##SFX(GLenum t, GLenum f, GLsizei w, GLsizei h) { handle_rb_storage(V, t, f, w, h); } \
static void APIENTRY w_RBStorageMS##SFX(GLenum t, GLsizei s, GLenum f, GLsizei w, GLsizei h) { handle_rb_storage_ms(V, t, s, f, w, h); } \
static void APIENTRY w_FBRB##SFX(GLenum t, GLenum a, GLenum rt, GLuint rb) { handle_fb_rb(V, t, a, rt, rb); } \
static void APIENTRY w_FBTex2D##SFX(GLenum t, GLenum a, GLenum tt, GLuint tx, GLint l) { handle_fb_tex2d(V, t, a, tt, tx, l); }

DEF_FBO_WRAPPERS(0, _core)
DEF_FBO_WRAPPERS(1, _arb)
DEF_FBO_WRAPPERS(2, _ext)

static PROC fbo_scale_proc(const char *name, PROC p)
{
    static const char *const sfx[3] = { "", "ARB", "EXT" };
    static const PROC fn_BindFB[3]     = { (PROC)w_BindFB_core, (PROC)w_BindFB_arb, (PROC)w_BindFB_ext };
    static const PROC fn_DelFB[3]      = { (PROC)w_DelFB_core, (PROC)w_DelFB_arb, (PROC)w_DelFB_ext };
    static const PROC fn_BindRB[3]     = { (PROC)w_BindRB_core, (PROC)w_BindRB_arb, (PROC)w_BindRB_ext };
    static const PROC fn_DelRB[3]      = { (PROC)w_DelRB_core, (PROC)w_DelRB_arb, (PROC)w_DelRB_ext };
    static const PROC fn_RBStorage[3]  = { (PROC)w_RBStorage_core, (PROC)w_RBStorage_arb, (PROC)w_RBStorage_ext };
    static const PROC fn_RBStorageMS[3]= { (PROC)w_RBStorageMS_core, (PROC)w_RBStorageMS_arb, (PROC)w_RBStorageMS_ext };
    static const PROC fn_FBRB[3]       = { (PROC)w_FBRB_core, (PROC)w_FBRB_arb, (PROC)w_FBRB_ext };
    static const PROC fn_FBTex2D[3]    = { (PROC)w_FBTex2D_core, (PROC)w_FBTex2D_arb, (PROC)w_FBTex2D_ext };
    int i;
    if ((!vp_scale_half && !readpix_cache && !fast_bufregion && !fast_hilite && !depth_cache && !samples_fix) || !p) return NULL;
    for (i = 0; i < 3; i++)
    {
        char buf[64];
        snprintf(buf, sizeof(buf), "glBindFramebuffer%s", sfx[i]);
        if (!strcmp(name, buf)) { r_BindFB[i] = (void *)p; return fn_BindFB[i]; }
        snprintf(buf, sizeof(buf), "glDeleteFramebuffers%s", sfx[i]);
        if (!strcmp(name, buf)) { r_DelFB[i] = (void *)p; return fn_DelFB[i]; }
        snprintf(buf, sizeof(buf), "glBindRenderbuffer%s", sfx[i]);
        if (!strcmp(name, buf)) { r_BindRB[i] = (void *)p; return fn_BindRB[i]; }
        snprintf(buf, sizeof(buf), "glDeleteRenderbuffers%s", sfx[i]);
        if (!strcmp(name, buf)) { r_DelRB[i] = (void *)p; return fn_DelRB[i]; }
        snprintf(buf, sizeof(buf), "glRenderbufferStorage%s", sfx[i]);
        if (!strcmp(name, buf)) { r_RBStorage[i] = (void *)p; return fn_RBStorage[i]; }
        snprintf(buf, sizeof(buf), "glRenderbufferStorageMultisample%s", sfx[i]);
        if (!strcmp(name, buf)) { r_RBStorageMS[i] = (void *)p; return fn_RBStorageMS[i]; }
        snprintf(buf, sizeof(buf), "glFramebufferRenderbuffer%s", sfx[i]);
        if (!strcmp(name, buf)) { r_FBRB[i] = (void *)p; return fn_FBRB[i]; }
        snprintf(buf, sizeof(buf), "glFramebufferTexture2D%s", sfx[i]);
        if (!strcmp(name, buf)) { r_FBTex2D[i] = (void *)p; return fn_FBTex2D[i]; }
    }
    return NULL;
}

PROC WINAPI wglGetProcAddress(LPCSTR name)
{
    PROC p = r_GetProcAddress(name);
    if (!name) return p;
    if (erstes_mal(name)) TRACE("wglGetProcAddress(%s) -> %s\n", name, p ? "present" : "NULL");
    {
        PROC eigen = bufregion_proc(name, p);
        if (eigen) return eigen;
    }
    {
        PROC fbo = fbo_scale_proc(name, p);
        if (fbo) return fbo;
    }
    if (!strcmp(name, "wglCreateContextAttribsARB"))
    {
        if (p && !r_CreateContextAttribsARB) r_CreateContextAttribsARB = (void *)p;
        return p ? (PROC)my_CreateContextAttribsARB : NULL;
    }
    if (!strcmp(name, "glFlush")) return (PROC)glFlush;
    if (p && (!strcmp(name, "glBlitFramebuffer") || !strcmp(name, "glBlitFramebufferARB") || !strcmp(name, "glBlitFramebufferEXT")))
    {
        if (!r_BlitFramebuffer) r_BlitFramebuffer = (void *)p;
        detect_wmgl();
        return (debug || vp_scale_half || is_wmgl) ? (PROC)my_BlitFramebuffer : p;
    }
    if (!strcmp(name, "glFinish")) return (PROC)glFinish;
    if (!strcmp(name, "glViewport")) return (PROC)glViewport;
    if (!strcmp(name, "glScissor")) return (PROC)glScissor;
    if (!strcmp(name, "glGetIntegerv")) return (PROC)glGetIntegerv;
    if (!strcmp(name, "glGetFloatv")) return (PROC)glGetFloatv;
    if (!strcmp(name, "glReadPixels")) return (PROC)glReadPixels;
    if (!strcmp(name, "glDrawPixels")) return (PROC)glDrawPixels;
    if (!strcmp(name, "glCopyPixels")) return (PROC)glCopyPixels;
    if (!strcmp(name, "glDrawBuffer")) return (PROC)glDrawBuffer;
    if (!strcmp(name, "glReadBuffer")) return (PROC)glReadBuffer;
    if (!strcmp(name, "glLogicOp")) return (PROC)glLogicOp;
    if (!strcmp(name, "glBegin")) return (PROC)glBegin;
    if (!strcmp(name, "glPushAttrib")) return (PROC)glPushAttrib;
    if (!strcmp(name, "glPopAttrib")) return (PROC)glPopAttrib;
    if (!strcmp(name, "glTexImage2D")) return (PROC)glTexImage2D;
    if (!strcmp(name, "glTexSubImage2D")) return (PROC)glTexSubImage2D;
    if (!strcmp(name, "glCopyTexImage2D")) return (PROC)glCopyTexImage2D;
    if (!strcmp(name, "glCopyTexSubImage2D")) return (PROC)glCopyTexSubImage2D;
    if (!strcmp(name, "glBindTexture")) return (PROC)glBindTexture;
    if (!strcmp(name, "glDeleteTextures")) return (PROC)glDeleteTextures;
    if (!strcmp(name, "glColorMask")) return (PROC)glColorMask;
    if (!strcmp(name, "glDepthMask")) return (PROC)glDepthMask;
    if (!strcmp(name, "glStencilMask")) return (PROC)glStencilMask;
    if (p && !strcmp(name, "glStencilMaskSeparate"))
    {
        if (!r_StencilMaskSeparate) r_StencilMaskSeparate = (void *)p;
        return (PROC)my_StencilMaskSeparate;
    }
    if (!strcmp(name, "glEnable")) return (PROC)glEnable;
    if (!strcmp(name, "glDisable")) return (PROC)glDisable;
    if (!strcmp(name, "glClear")) return (PROC)glClear;
    if (!strcmp(name, "glDrawArrays")) return (PROC)glDrawArrays;
    if (!strcmp(name, "glDrawElements")) return (PROC)glDrawElements;
    if (p && !strcmp(name, "glDrawRangeElements"))
    {
        if (!r_glDrawRangeElements) r_glDrawRangeElements = (void *)p;
        return (PROC)my_DrawRangeElements;
    }
    {
        PROC buffer = buffer_proc(name, p);
        if (buffer) return buffer;
    }
    {
        PROC draw = ext_draw_proc(name, p);
        if (draw) return draw;
    }
    return glt_proc(name, p);
}

/* ---- Loading ---- */
static BOOL load_real(HMODULE self)
{
    WCHAR path[MAX_PATH], *slash;
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return FALSE;
    if ((slash = wcsrchr(path, L'\\'))) slash[1] = 0;
    if (wcslen(path) + 14 >= MAX_PATH) return FALSE;
    wcscat(path, L"wmgl_opengl32.dll");
    if (!(real = LoadLibraryW(path))) return FALSE;

#define GET(var, name) if (!(var = (void *)GetProcAddress(real, name))) return FALSE
    GET(r_ChoosePixelFormat, "wglChoosePixelFormat");
    GET(r_DescribePixelFormat, "wglDescribePixelFormat");
    GET(r_GetPixelFormat, "wglGetPixelFormat");
    GET(r_SetPixelFormat, "wglSetPixelFormat");
    GET(r_CreateContext, "wglCreateContext");
    GET(r_DeleteContext, "wglDeleteContext");
    GET(r_MakeCurrent, "wglMakeCurrent");
    GET(r_GetCurrentDC, "wglGetCurrentDC");
    GET(r_GetCurrentContext, "wglGetCurrentContext");
    GET(r_SwapBuffers, "wglSwapBuffers");
    GET(r_ShareLists, "wglShareLists");
    GET(r_GetProcAddress, "wglGetProcAddress");
    GET(r_glFlush, "glFlush");
    GET(r_glDrawBuffer, "glDrawBuffer");
    GET(r_glCopyPixels, "glCopyPixels");
    GET(r_glLogicOp, "glLogicOp");
    GET(r_glPopClientAttrib, "glPopClientAttrib");
    GET(r_glBegin, "glBegin");
    GET(r_glEnable, "glEnable");
    GET(r_glDisable, "glDisable");
    GET(r_glDrawPixels, "glDrawPixels");
    GET(r_glGetString, "glGetString");
    GET(r_CreateLayerContext, "wglCreateLayerContext");
    GET(r_DescribeLayerPlane, "wglDescribeLayerPlane");
    GET(r_SwapLayerBuffers, "wglSwapLayerBuffers");
    GET(r_RealizeLayerPalette, "wglRealizeLayerPalette");
    GET(r_SetLayerPaletteEntries, "wglSetLayerPaletteEntries");
    GET(r_GetLayerPaletteEntries, "wglGetLayerPaletteEntries");
    GET(r_glFinish, "glFinish");
    GET(r_glReadPixels, "glReadPixels");
    GET(r_glGetIntegerv, "glGetIntegerv");
    GET(r_glGetFloatv, "glGetFloatv");
    GET(r_glReadBuffer, "glReadBuffer");
    GET(r_glPixelStorei, "glPixelStorei");
    GET(r_glGetError, "glGetError");
    GET(r_glViewport, "glViewport");
    GET(r_glScissor, "glScissor");
    GET(r_glTexImage2D, "glTexImage2D");
    GET(r_glTexSubImage2D, "glTexSubImage2D");
    GET(r_glCopyTexImage2D, "glCopyTexImage2D");
    GET(r_glCopyTexSubImage2D, "glCopyTexSubImage2D");
    GET(r_glBindTexture, "glBindTexture");
    GET(r_glDeleteTextures, "glDeleteTextures");
    GET(r_glColorMask, "glColorMask");
    GET(r_glDepthMask, "glDepthMask");
    GET(r_glStencilMask, "glStencilMask");
    GET(r_glNewList, "glNewList");
    GET(r_glEndList, "glEndList");
    GET(r_glPushAttrib, "glPushAttrib");
    GET(r_glPopAttrib, "glPopAttrib");
    GET(r_glClear, "glClear");
    GET(r_glClearColor, "glClearColor");
    GET(r_glDrawArrays, "glDrawArrays");
    GET(r_glDrawElements, "glDrawElements");
    GET(r_glRectf, "glRectf");
    GET(r_glRectd, "glRectd");
    GET(r_glRecti, "glRecti");
    GET(r_glBitmap, "glBitmap");
#undef GET
    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        const char *d = getenv("MEMDC_GL_DEBUG");
        const char *pf = getenv("MEMDC_GL_PERF");
        const char *pfu = getenv("MEMDC_GL_PERF_UI");
        const char *ff = getenv("MEMDC_GL_FAST_FINISH");
        const char *sbf = getenv("MEMDC_GL_SKIP_BACK_FINISH");
        const char *wc = getenv("MEMDC_GL_WMGL_COALESCE");
        const char *sd = getenv("MEMDC_GL_SKIP_DUP");
        const char *fbuf = getenv("MEMDC_GL_FRONT_FLUSH");
        const char *vs = getenv("MEMDC_GL_VSYNC");
        const char *wb = getenv("MEMDC_GL_WMGL_BACKSTAGE");
        const char *rp = getenv("MEMDC_GL_REMOTE_POLL");
        const char *ckf = getenv("MEMDC_GL_COLORKEY_FIX");
        const char *hs = getenv("MEMDC_GL_HIDE_SHADOWS");
        const char *olf = getenv("MEMDC_GL_OPAQUE_LAYERED_FAST");
        const char *ip = getenv("MEMDC_GL_INSTANT_POPUP");
        const char *rpc = getenv("MEMDC_GL_READPIX_CACHE");
        const char *maf = getenv("MEMDC_GL_MSHTML_ADJ_FIX");
        const char *mff = getenv("MEMDC_GL_MAXFRAME_FIX");
        const char *sgf = getenv("MEMDC_GL_SIZEGRIP_FIX");
        const char *ep = getenv("MEMDC_GL_EARLY_PRESENT");
        const char *hc = getenv("MEMDC_GL_HIDE_COVERED");
        const char *ts = getenv("MEMDC_GL_TEX_SEED");
        const char *pbr = getenv("MEMDC_GL_PBO_READ");
        const char *gsp = getenv("MEMDC_GL_GECKO_SHORTPATH");
        const char *idp = getenv("MEMDC_GL_IDLE_PEEK");
        const char *idw = getenv("MEMDC_GL_IDLE_WALK");
        const char *idq = getenv("MEMDC_GL_IDLE_QUIET");
        const char *tui = getenv("MEMDC_GL_TRACE_UI");
        const char *hvt = getenv("MEMDC_GL_HOVER_TIMER");
        const char *osf = getenv("MEMDC_GL_ONSCREEN_FIX");
        const char *blt = getenv("MEMDC_GL_BAR_LATER");
        const char *pnh = getenv("MEMDC_GL_PANEL_HOLD");
        const char *skh = getenv("MEMDC_GL_SKETCH_HOOKS");
        const char *sug = getenv("MEMDC_GL_SUGGEST_FONT");
        const char *hod = getenv("MEMDC_GL_HOLE_DELAY");
        const char *sha = getenv("MEMDC_GL_SHOW_AGAIN");
        const char *vcl = getenv("MEMDC_GL_VIEW_COPY_LATER");
        const char *ttw = getenv("MEMDC_GL_TOOLTIP_WARM");
        const char *web = getenv("MEMDC_GL_WEB_EARLY");
        const char *pad = getenv("MEMDC_GL_TRACKPAD");
        const char *fab = getenv("MEMDC_GL_FAST_APPBAR");
        const char *fhi = getenv("MEMDC_GL_FAST_HILITE");
        const char *fbr = getenv("MEMDC_GL_FAST_BUFREGION");
        const char *xfp = getenv("MEMDC_GL_XTP_FAST_PANEL");
        const char *frk = getenv("MEMDC_GL_FAST_RENDER_KEYS");
        const char *fdp = getenv("MEMDC_GL_FAST_DRAWPIX");
        const char *dpc = getenv("MEMDC_GL_DEPTH_CACHE");
        const char *dcf = getenv("MEMDC_GL_DEPTH_COPY_FIX");
        const char *kdp = getenv("MEMDC_GL_KEEP_DEPTH");
        const char *qch = getenv("MEMDC_GL_QUERY_CACHE");
        const char *spf = getenv("MEMDC_GL_SAMPLES_FIX");
        const char *nwf = getenv("MEMDC_GL_NEW_WINDOW_FILL");
        const char *kfr = getenv("MEMDC_GL_KEEP_FRAMES");
        const char *wcms = getenv("MEMDC_GL_WMGL_COALESCE_MS");
        const char *hl = getenv("MEMDC_GL_HANGLOG");
        const char *dl = getenv("MEMDC_GL_DEBUG_LAYERED");
        const char *lm = getenv("MEMDC_GL_LAZY_MEMDC");
        const char *fbgr = getenv("MEMDC_GL_FAST_BGR");
        const char *ru = getenv("MEMDC_GL_RETINA_UI");
        const char *rv = getenv("MEMDC_GL_RETINA_VIEWPORT");
        self_inst = inst;
        debug = d && *d && *d != '0';
        perf = pf && *pf && *pf != '0';
        perf_ui = pfu && *pfu && *pfu != '0';
        fast_finish = !(ff && *ff == '0');
        skip_back_finish = sbf && *sbf && *sbf != '0';
        wmgl_coalesce = !(wc && *wc == '0');
        skip_dup = sd && *sd && *sd != '0';
        QueryPerformanceFrequency(&perf_qpc_freq);
        front_flush = fbuf && *fbuf && *fbuf != '0';
        wmgl_vsync = vs && *vs == '1';
        wmgl_backstage = !(wb && *wb == '0');
        wmgl_remote_poll = (rp && *rp == '1');
        colorkey_fix = !(ckf && *ckf == '0');
        hide_shadows = !(hs && *hs == '0');
        opaque_layered_fast = !(olf && *olf == '0');
        instant_popup = !(ip && *ip == '0');
        readpix_cache = !(rpc && *rpc == '0');
        mshtml_adj_fix = !(maf && *maf == '0');
        maxframe_fix = !(mff && *mff == '0');
        sizegrip_fix = !(sgf && *sgf == '0');
        early_present = !(ep && *ep == '0');
        hide_covered = !(hc && *hc == '0');
        tex_seed = !(ts && *ts == '0');
        pbo_read = !(pbr && *pbr == '0');
        gecko_shortpath = !(gsp && *gsp == '0');
        ui_idle.peek = !(idp && *idp == '0');
        ui_idle.walk = !(idw && *idw == '0');
        ui_idle.quiet = !(idq && *idq == '0');
        ui_trace.on = tui && *tui && *tui != '0';
        ui_tools.timers = !(hvt && *hvt == '0');
        ui_tools.onscreen = !(osf && *osf == '0');
        ui_tools.log = ui_bar.log = ui_hole.log = ui_echo.log = ui_ole.log = ui_trace.on;
        ui_ole.off = skh && *skh == '1';
        ui_suggest.on = !(sug && *sug == '0');
        ui_suggest.log = ui_trace.on;
        ui_echo.on = !(sha && *sha == '0');
        ui_post.on = !(vcl && *vcl == '0');
        ui_trace_in_box = is_in_view_box;
        ui_trace_calls = ui_calls_loop;
        if (hod && *hod) ui_hole.ms = atoi(hod);
        ui_bar.on = !(blt && *blt == '0');
        ui_panel.on = !(pnh && *pnh == '0');
        ui_panel.log = ui_trace.on;
        ui_idle_waiting = ui_message_loop_waits;
        ui_warm.on = !(ttw && *ttw == '0');
        ui_warm.log = ui_trace.on;
        ui_warm_init();
        ui_web.on = !(web && *web == '0');
        ui_web.log = ui_trace.on;
        ui_pad.on = !(pad && *pad == '0');
        ui_pad.log = ui_trace.on;
        ui_pad.two = ui_pad_choice(getenv("MEMDC_GL_TRACKPAD_TWO"), UI_PAD_PAN);
        ui_pad.three = ui_pad_choice(getenv("MEMDC_GL_TRACKPAD_THREE"), UI_PAD_TURN);
        fast_appbar = !(fab && *fab == '0');
        fast_hilite = (fhi && *fhi) ? atoi(fhi) : 1;
        fast_bufregion = !(fbr && *fbr == '0');
        xtp_fast_panel = !(xfp && *xfp == '0');
        fast_render_keys = !(frk && *frk == '0');
        fast_drawpix = !(fdp && *fdp == '0');
        depth_cache = !(dpc && *dpc == '0');
        depth_copy_fix = !(dcf && *dcf == '0');
        if (kdp && *kdp) keep_depth = atoi(kdp);
        query_cache = !(qch && *qch == '0');
        samples_fix = !(spf && *spf == '0');
        new_window_fill = !(nwf && *nwf == '0');
        if (kfr && *kfr) keep_frames = min(max(atoi(kfr), 0), 0xffff);
        if (wcms && *wcms)
        {
            int ms = atoi(wcms);
            if (ms < 1) ms = 1;
            if (ms > 33) ms = 33;
            wmgl_coalesce_ms = ms;
        }
        hanglog_ms = hl ? atoi(hl) : 0;
        debug_layered = dl && *dl && *dl != '0';
        lazy_memdc = !(lm && *lm == '0');
        fast_bgr = !(fbgr && *fbgr == '0');
        vp_scale_half = (ru && *ru == '1') && !(rv && *rv == '1');
        InitializeCriticalSection(&lock);
        InitializeCriticalSection(&bgr_lock);
        InitializeCriticalSection(&rpix_lock);
        InitializeCriticalSection(&gsp_cs);
        InitializeCriticalSection(&ulw_lock);
        tls_cur = TlsAlloc();
        tls_glstate = TlsAlloc();
        DisableThreadLibraryCalls(inst);
        if (!load_real(inst))
        {
            fprintf(stderr, "memdc_gl: wmgl_opengl32.dll missing or incomplete\n");
            return FALSE;
        }
        glt_init();
        check_wmgl_vp();
        setup_backend_hooks();
        setup_trnsup_hook();
        prepare_process_exit();
        install_flush_wb_fix();
        install_xtp_atlas_fix();
        install_xtp_panel_fix();
        ui_web_start();
        TRACE("loaded, WineMetalGL opengl32 as wmgl_opengl32.dll (fast_finish=%d, half_vp=%d)\n", fast_finish, vp_scale_half);
    }
    else if (reason == DLL_PROCESS_DETACH && !process_exiting())
    {
        remove_trnsup_hook();
    }
    return TRUE;
}
