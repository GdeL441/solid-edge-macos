/* Trackpad gestures over the 3D view (docs/trackpad.md). Included by memdc_gl.c and tests/ui_pad_test.c.
 *
 * winemac.drv turns every scroll event into wheel messages, whether it came from a wheel or from two fingers, and drops the
 * rest. Here its -[WineApplicationController handleEvent:] is replaced in memory. Events of a trackpad over a 3D view move
 * the camera; everything else, a mouse with a wheel included, goes on to winemac.drv as before.
 *
 *   main thread of macOS    ui_pad_event looks at each event and adds up the movement. No Windows calls are possible here.
 *   a thread of its own     waits for that, finds the window under the pointer, and wakes the thread of the view
 *   thread of the view      hands the view a turn of the wheel, so that Solid Edge does all it does while zooming (fast display,
 *                           redraw, the end after a pause), and replaces the wheel's zoom with the movement of the fingers.
 *                           Turning the model is an ordinary drag with the middle button.
 *
 * The sheet of a draft pans and zooms in the same way (ui_pad_sheet_zoom); there is nothing to turn, so three fingers are left alone.
 *
 *   MEMDC_GL_TRACKPAD=0         all off
 *   MEMDC_GL_TRACKPAD_TWO       two fingers: pan (default), turn, or 0 for zoom as winemac.drv has it. With Option: the other one
 *   MEMDC_GL_TRACKPAD_THREE     three fingers: turn (default), pan, or 0
 */
#ifndef UI_PAD_H
#define UI_PAD_H

#include "ui_trace.h"
#include "ui_idle.h"
#include "ui_hole.h"
#include "ui_pad_mac.h"
#include <windows.h>
#include <math.h>

#define UI_PAD_CLASS     "SEMacTrackpad"
#define UI_PAD_WM        (WM_APP + 0x51)
#define UI_PAD_CAMERA    0x88               /* size of Visual.dll's tagGCamera */
#define UI_PAD_ORIENT_PAN 4                 /* GCameraOrientType */
#define UI_PAD_LAG       0.0085             /* seconds, one report of the trackpad: how far ui_pad_where stays behind */
#define UI_PAD_TIMER     1
#define UI_PAD_START     3                  /* pixels before three resting fingers count as a drag */

/* JSheetView::IJViewManipPaperImp in sheetvw.dvx */
typedef LONG (WINAPI *ui_pad_level_fn)(void *, double *);
typedef LONG (WINAPI *ui_pad_pan_fn)(void *, int, int);
typedef LONG (WINAPI *ui_pad_to_level_fn)(void *, double, POINT);
static struct { ui_pad_level_fn level; ui_pad_pan_fn pan; ui_pad_to_level_fn zoom; } ui_pad_sheet;

/* ---- finding what is needed in winemac.so ---- */
struct ui_pad_image { BYTE *base; uint64_t text; struct ui_macho_symbol *syms; char *names; uint32_t nsyms, name_size; };

/* What a loaded library's pointer to an imported function holds, or NULL. Fills in `img` for ui_pad_symbol. */
static void *ui_pad_import(BYTE *base, const char *symbol, struct ui_pad_image *img)
{
    struct ui_macho_header *h = (void *)base;
    struct ui_macho_symtab *st = NULL;
    struct ui_macho_dysymtab *dy = NULL;
    uint64_t link_addr = 0, link_off = 0, link_size = 0;
    uint32_t i, k, n, pass, pos, *indirect = NULL;

    memset(img, 0, sizeof(*img));
    if (h->magic != 0xfeedfacf || h->cpu != 0x01000007 || h->cmds_size > 0x4000) return NULL;
    for (pass = 0; pass < 2; pass++)
    {
        for (i = 0, pos = sizeof(*h); i < h->ncmds && pos + 8 <= sizeof(*h) + h->cmds_size; i++)
        {
            uint32_t *cmd = (uint32_t *)(base + pos);
            if (cmd[1] < 8) return NULL;
            pos += cmd[1];
            if (cmd[0] == 0x2) st = (void *)cmd;
            else if (cmd[0] == 0xb) dy = (void *)cmd;
            else if (cmd[0] == 0x19)
            {
                struct ui_macho_segment *seg = (void *)cmd;
                struct ui_macho_section *s = (void *)(seg + 1);
                if (!strcmp(seg->name, "__TEXT")) img->text = seg->vmaddr;
                if (!strcmp(seg->name, "__LINKEDIT"))
                { link_addr = seg->vmaddr; link_off = seg->fileoff; link_size = seg->filesize; }
                for (k = 0; pass && k < seg->nsects; k++)
                {
                    if ((s[k].flags & 0xff) != 6 && (s[k].flags & 0xff) != 7) continue;  /* pointers to imports */
                    if (s[k].first + s[k].size / 8 > dy->nindirect) continue;
                    for (n = 0; n < s[k].size / 8; n++)
                    {
                        uint32_t sym = indirect[s[k].first + n];
                        if (sym >= img->nsyms || img->syms[sym].name >= img->name_size) continue;
                        if (!strcmp(img->names + img->syms[sym].name, symbol))
                            return ((void **)(base + (s[k].addr - img->text)))[n];
                    }
                }
            }
        }
        if (pass || !st || !dy || !link_addr || st->symoff < link_off || st->stroff < link_off || dy->indirectoff < link_off ||
            st->symoff - link_off + st->nsyms * 16ull > link_size || (uint64_t)st->stroff - link_off + st->strsize > link_size ||
            dy->indirectoff - link_off + dy->nindirect * 4ull > link_size)
            return NULL;
        img->base = base;
        img->syms = (void *)(base + (link_addr - img->text) + (st->symoff - link_off));
        img->names = (char *)(base + (link_addr - img->text) + (st->stroff - link_off));
        img->nsyms = st->nsyms;
        img->name_size = st->strsize;
        indirect = (void *)(base + (link_addr - img->text) + (dy->indirectoff - link_off));
    }
    return NULL;
}

/* Address of a variable of the library itself, or NULL. */
static void *ui_pad_symbol(const struct ui_pad_image *img, const char *symbol)
{
    uint32_t i;
    for (i = 0; i < img->nsyms; i++)
        if ((img->syms[i].type & 0xee) == 0xe && img->syms[i].name < img->name_size &&
            !strcmp(img->names + img->syms[i].name, symbol))
            return img->base + (img->syms[i].value - img->text);
    return NULL;
}

static BOOL ui_pad_find(void)
{
    typedef LONG (WINAPI *query_fn)(HANDLE, const void *, int, void *, SIZE_T, SIZE_T *);
    HMODULE mod = GetModuleHandleW(L"winemac.drv");
    query_fn query = (query_fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryVirtualMemory");
    struct ui_pad_image img;
    void *funcs = NULL;
    BYTE *base;
    int i;

    /* 1000, MemoryWineUnixFuncs: as in ui_hole.h */
    if (!mod || !query || query(GetCurrentProcess(), mod, 1000, &funcs, sizeof(funcs), NULL) || !funcs) return FALSE;
    base = (BYTE *)((ULONG_PTR)funcs & ~(ULONG_PTR)0xfff);
    for (i = 0; i < 1024 && *(uint32_t *)base != 0xfeedfacf; i++) base -= 0x1000;
    if (*(uint32_t *)base != 0xfeedfacf) return FALSE;
    ui_pad.dlsym = (void *)ui_pad_import(base, "_dlsym", &img);
    ui_pad.retina = ui_pad_symbol(&img, "_retina_on");
    ui_pad.offset = ui_pad_symbol(&img, "_macdrv_desktop_offset");
    return ui_pad.dlsym && ui_pad.retina && ui_pad.offset;
}

/* ---- the thread in between ---- */
static double ui_pad_now(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart / f.QuadPart;
}

/* By class, so that the first gesture in a window that has just opened counts, before the window has seen any message. */
static int ui_pad_kind(HWND hwnd)
{
    char cls[32];

    if (!hwnd || !GetClassNameA(hwnd, cls, sizeof(cls)) || !IsWindowEnabled(GetAncestor(hwnd, GA_ROOT))) return UI_PAD_OTHER;
    if (ui_pad.view_proc && !strcmp(cls, "Jupiter 3D View")) return UI_PAD_VIEW;       /* view.dvx */
    if (ui_pad_sheet.zoom && !strcmp(cls, "SheetClient")) return UI_PAD_SHEET;
    return UI_PAD_OTHER;
}

/* The difference between the clocks is what the quickest delivery of an event suggests. */
static void ui_pad_clock(void)
{
    static LONG seen;
    const struct ui_pad_track *const all[] = { &ui_pad.pan, &ui_pad.turn };
    LONG n = ui_pad.pan.n + ui_pad.turn.n;
    double late, newest = 0;
    int i;

    if (n == seen) return;
    seen = n;
    for (i = 0; i < 2; i++)
        if (all[i]->n) newest = max(newest, all[i]->at[(all[i]->n - 1) % UI_PAD_TRACK].time);
    late = ui_pad_now() - newest;
    if (ui_pad.fresh || late < ui_pad.behind) ui_pad.behind = late;
    ui_pad.fresh = FALSE;
}

/* After each wake-up: answers a question of the main thread, or passes the movement on. */
static void ui_pad_relay(void)
{
    LONG id = ui_pad.asked;

    ui_pad_clock();
    if (ui_pad.missed != ui_pad.missed_told)
    {
        ui_pad.missed_told = ui_pad.missed;
        if (ui_pad.missed_told <= 200)      /* also without MEMDC_GL_TRACE_UI: rare, and hard to repeat */
            fprintf(stderr, "ui   trackpad: a press went to Windows with %ld contacts, %ld touching, three fingers %ld ms ago, %s\n",
                    ui_pad.missed_contacts, ui_pad.missed_touching, ui_pad.missed_ms, ui_pad.missed_over == -1 ? "so not a three-finger drag" :
                    ui_pad.missed_over == -2 ? "window under the pointer not known in time" : "not over a 3D view");
    }
    if (id != ui_pad.answered)
    {
        POINT p = { ui_pad.x, ui_pad.y };
        HWND hwnd = WindowFromPoint(p);
        LONG over = ui_pad.over = ui_pad_kind(hwnd);
        ui_pad.fresh = TRUE;
        if (over == UI_PAD_VIEW || over == UI_PAD_SHEET)
        {
            ui_pad.target = hwnd;
            ui_pad.tx = p.x;
            ui_pad.ty = p.y;
        }
        InterlockedExchange(&ui_pad.answered, id);
        if (ui_pad.log)
        {
            static const char *const names[] = { "", ", a 3D view", ", a sheet" };
            char cls[64] = "";
            GetClassNameA(hwnd, cls, sizeof(cls));
            fprintf(stderr, "ui   trackpad: gesture at %ld,%ld over %p %s%s\n", p.x, p.y, (void *)hwnd, cls,
                    names[over]);
            fprintf(stderr, "ui   trackpad: %ld fingers now, %ld reports; so far %ld scrolls, %ld pinches, %ld touches, %ld three-finger drags\n",
                    ui_pad.contacts, ui_pad.frames, ui_pad.seen_scroll, ui_pad.seen_pinch, ui_pad.seen_touch, ui_pad.seen_held);
        }
    }
    if ((ui_pad.pan.n != ui_pad.pan_told || ui_pad.turn.n != ui_pad.turn_told || ui_pad.mag || !ui_pad.turning) &&
        !InterlockedExchange(&ui_pad.posted, 1) && !PostMessageW(ui_pad.window, UI_PAD_WM, 0, 0))
        InterlockedExchange(&ui_pad.posted, 0);
}

static DWORD WINAPI ui_pad_thread(void *arg)
{
    static void *const table[] = { (void *)ui_pad_unix_start, (void *)ui_pad_unix_wait };
    ui_pad_unix_fn *dispatcher = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_unix_call_dispatcher");
    LONG err;

    if (!dispatcher || !*dispatcher || !(ui_pad.dlsym || ui_pad_find()))
    {
        if (ui_pad.log) fprintf(stderr, "ui   trackpad: winemac.so looks different, left alone\n");
        ui_pad.started = -1;
        return 0;
    }
    err = (*dispatcher)((UINT64)(ULONG_PTR)table, 0, NULL);
    if (ui_pad.log) fprintf(stderr, "ui   trackpad: %s (%ld)\n", err ? "not started" : "gestures are on", err);
    if (err) { ui_pad.started = -1; return 0; }
    for (;;)
    {
        (*dispatcher)((UINT64)(ULONG_PTR)table, 1, NULL);
        ui_pad_relay();
    }
}

/* ---- thread of the views ---- */
static LPARAM ui_pad_point(int x, int y)
{
    return MAKELPARAM((short)min(max(x, -32000), 32000), (short)min(max(y, -32000), 32000));
}

/* The wheel starts the fast display and ends it after a pause; the zoom that comes with it is undone in ui_pad_view_proc. */
static void ui_pad_camera(HWND view, int px, int py, double factor)
{
    ui_pad.px = px;
    ui_pad.py = py;
    ui_pad.factor = factor;
    ui_pad.at.x = ui_pad.tx;
    ui_pad.at.y = ui_pad.ty;
    ui_pad.moving = TRUE;
    ui_pad.moved = FALSE;
    SendMessageW(view, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), ui_pad_point(ui_pad.tx, ui_pad.ty));
    ui_pad.moving = FALSE;
}

static void ui_pad_button(HWND view, UINT msg)
{
    ui_pad.own = TRUE;
    SendMessageW(view, msg, msg == WM_MBUTTONUP ? 0 : MK_MBUTTON,
                 ui_pad_point(ui_pad.drag_from.x + (int)(ui_pad.turned_x / UI_PAD_SUB),
                              ui_pad.drag_from.y + (int)(ui_pad.turned_y / UI_PAD_SUB)));
    ui_pad.own = FALSE;
}

static void ui_pad_drag(HWND view, LONG64 dx, LONG64 dy, BOOL on)
{
    static HWND at;

    if (ui_pad.dragging && (at != view || !IsWindow(at)))
    {
        if (IsWindow(at)) ui_pad_button(at, WM_MBUTTONUP);
        ui_pad.dragging = FALSE;
        ui_pad.turned_x = ui_pad.turned_y = 0;
    }
    ui_pad.turned_x += dx;
    ui_pad.turned_y += dy;
    if (!ui_pad.dragging && (dx || dy))
    {
        LONG64 x = ui_pad.turned_x / UI_PAD_SUB, y = ui_pad.turned_y / UI_PAD_SUB;
        if (x * x + y * y >= UI_PAD_START * UI_PAD_START && IsWindow(view))
        {
            LONG64 tx = ui_pad.turned_x, ty = ui_pad.turned_y;
            ui_pad.drag_from.x = ui_pad.tx;
            ui_pad.drag_from.y = ui_pad.ty;
            ScreenToClient(view, &ui_pad.drag_from);
            at = view;
            ui_pad.turned_x = ui_pad.turned_y = 0;
            ui_pad_button(view, WM_MBUTTONDOWN);
            ui_pad.turned_x = tx;
            ui_pad.turned_y = ty;
            ui_pad.dragging = TRUE;
        }
    }
    if (ui_pad.dragging && (dx || dy)) ui_pad_button(at, WM_MOUSEMOVE);
    if (!on)
    {
        if (ui_pad.dragging) ui_pad_button(at, WM_MBUTTONUP);
        ui_pad.dragging = FALSE;
        ui_pad.turned_x = ui_pad.turned_y = 0;
    }
}

/* How far the fingers have moved since the last call. The trackpad reports 120 times a second and a frame takes, say, 12 ms: with
 * all that has arrived, one frame would get one report and the next one two, and the model would move in uneven steps. So
 * take where the fingers were a fixed time ago, between two reports. FALSE: there is more to come without a new report. */
static BOOL ui_pad_where(struct ui_pad_track *t, double until, LONG64 *dx, LONG64 *dy)
{
    LONG n = t->n, i = n - 1, k;
    LONG64 x = t->done_x, y = t->done_y;
    BOOL all = TRUE;

    *dx = *dy = 0;
    if (!n) return TRUE;
    while (i > 0 && i > n - UI_PAD_TRACK / 2 && t->at[i % UI_PAD_TRACK].time > until) i--;
    k = i % UI_PAD_TRACK;
    if (t->at[k].time <= until || i == n - UI_PAD_TRACK / 2)
    {
        x = t->at[k].x;
        y = t->at[k].y;
        if (i < n - 1)
        {
            LONG next = (i + 1) % UI_PAD_TRACK;
            double part = (until - t->at[k].time) / (t->at[next].time - t->at[k].time);
            part = part > 0 ? min(part, 1) : 0;
            x += (LONG64)((t->at[next].x - x) * part);
            y += (LONG64)((t->at[next].y - y) * part);
            all = FALSE;
        }
    }
    else all = FALSE;
    *dx = x - t->done_x;
    *dy = y - t->done_y;
    t->done_x = x;
    t->done_y = y;
    return all;
}

static BOOL ui_pad_active(void) { return GetTickCount() - ui_pad.active < 150; }

static void ui_pad_apply(void)
{
    HWND view = ui_pad.target;
    LONG64 x, y, tx, ty, m;
    double until;
    BOOL turning, all;
    int px, py;

    if (ui_pad.busy) { ui_pad.again = TRUE; return; }
    ui_pad.busy = TRUE;
    turning = ui_pad.turning;               /* before the movement, so that none is left after the end */
    ui_pad.pan_told = ui_pad.pan.n;
    ui_pad.turn_told = ui_pad.turn.n;
    until = ui_pad_now() - ui_pad.behind - UI_PAD_LAG;
    if (until > ui_pad.until) ui_pad.until = until;     /* never back */
    all = ui_pad_where(&ui_pad.pan, ui_pad.until, &x, &y);
    ui_pad.rest_x += x;
    ui_pad.rest_y += y;
    all &= ui_pad_where(&ui_pad.turn, turning ? ui_pad.until : 1e300, &tx, &ty);
    m = InterlockedExchange64(&ui_pad.mag, 0);
    x = ui_pad.rest_x / UI_PAD_SUB;
    y = ui_pad.rest_y / UI_PAD_SUB;
    ui_pad.rest_x -= x * UI_PAD_SUB;
    ui_pad.rest_y -= y * UI_PAD_SUB;
    if (x || y || m || tx || ty) ui_pad.active = GetTickCount();
    px = (int)x;
    py = (int)y;
    if ((px || py || m) && IsWindow(view))
    {
        double start = ui_pad_now();
        ui_pad_camera(view, px, py, exp((double)m / UI_PAD_MAG));
        if (ui_pad.log && ui_pad.over == UI_PAD_SHEET && ui_trace_here())
        {
            ui_trace_line();
            ui_trace_text("trackpad: sheet by %d,%d%s in %.1f, fingers at %.4f\n", px, py, m ? " and zoom" : "",
                          (ui_pad_now() - start) * 1000, ui_pad.until);
        }
    }
    if (tx || ty || ui_pad.dragging || ui_pad.turned_x || ui_pad.turned_y) ui_pad_drag(view, tx, ty, turning);
    if (!all) SetTimer(ui_pad.window, UI_PAD_TIMER, USER_TIMER_MINIMUM, NULL);     /* for the end, when no more reports come */
    ui_pad.busy = FALSE;
    if (ui_pad.again && !InterlockedExchange(&ui_pad.posted, 1)) PostMessageW(ui_pad.window, UI_PAD_WM, 0, 0);
    ui_pad.again = FALSE;
}

static LRESULT CALLBACK ui_pad_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER)
    {
        KillTimer(hwnd, UI_PAD_TIMER);
        ui_pad_apply();
        return 0;
    }
    if (msg != UI_PAD_WM) return DefWindowProcW(hwnd, msg, wp, lp);
    InterlockedExchange(&ui_pad.posted, 0);
    ui_pad_apply();
    return 0;
}

static void ui_pad_start(void)
{
    WNDCLASSA wc = { 0 };
    HANDLE thread;

    if (ui_pad.started || !ui_pad.on) return;
    ui_pad.started = 1;
    ui_idle_hold = ui_pad_active;
    wc.lpfnWndProc = ui_pad_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = UI_PAD_CLASS;
    RegisterClassA(&wc);
    ui_pad.window = CreateWindowA(UI_PAD_CLASS, "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (ui_pad.window && (thread = CreateThread(NULL, 0, ui_pad_thread, NULL, 0, NULL))) CloseHandle(thread);
    else ui_pad.started = -1;
}

/* A real move of the mouse has no middle button in it and would end the drag of the fingers. */
static BOOL ui_pad_foreign_move(UINT msg) { return msg == WM_MOUSEMOVE && ui_pad.dragging && !ui_pad.own; }

static LONG WINAPI ui_pad_view_can(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, DWORD flags)
{
    ui_pad_start();                         /* normally the message loop has done that */
    if (ui_pad_foreign_move(msg)) return E_NOTIMPL;
    return ui_pad.view_can(hwnd, msg, wp, lp, flags);
}

static LONG WINAPI ui_pad_view_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, DWORD flags, void *context, void *camera,
                                    int *changed, int *b, int *c, int *d)
{
    BYTE before[UI_PAD_CAMERA];
    LONG ret;

    if (ui_pad_foreign_move(msg)) return E_NOTIMPL;
    if (msg != WM_MOUSEWHEEL || !ui_pad.moving || ui_pad.moved || !camera)
        return ui_pad.view_proc(hwnd, msg, wp, lp, flags, context, camera, changed, b, c, d);
    memcpy(before, camera, sizeof(before));
    ret = ui_pad.view_proc(hwnd, msg, wp, lp, flags, context, camera, changed, b, c, d);
    memcpy(camera, before, sizeof(before));
    ui_pad.moved = TRUE;
    if (ui_pad.px || ui_pad.py)
    {
        POINT from = { 0, 0 }, to = { ui_pad.px, ui_pad.py };
        ui_pad.orient(camera, UI_PAD_ORIENT_PAN, &from, &from, &to);
    }
    if (ui_pad.factor != 1)
    {
        POINT at = ui_pad.at;
        ScreenToClient(hwnd, &at);
        ui_pad.zoom(camera, ui_pad.factor, &at);
    }
    return ret;
}

/* mod: view.dvx with its imports resolved */
static void ui_pad_patch(HMODULE mod)
{
    static const char proc[] = "?JDisplayWindowProc@@YAJPEAUHWND__@@I_K_JKPEAVJDisplayContext@@PEAUtagGCamera@@PEAH555@Z";
    static const char can[] = "?JDisplayWindowProcSupported@@YAJPEAUHWND__@@I_K_JK@Z";
    HMODULE vis = GetModuleHandleW(L"Visual.dll");

    if (!mod || !vis || !ui_pad.on || ui_pad.view_proc) return;
    ui_pad.zoom = (void *)GetProcAddress(vis, "?Zoom@tagGCamera@@QEAAJNAEBUtagPOINT@@@Z");
    ui_pad.orient = (void *)GetProcAddress(vis, "?Orient@tagGCamera@@QEAAJW4GCameraOrientType@@AEBUtagPOINT@@11@Z");
    ui_pad.view_proc = (void *)GetProcAddress(vis, proc);
    ui_pad.view_can = (void *)GetProcAddress(vis, can);
    if (!ui_pad.zoom || !ui_pad.orient || !ui_pad.view_proc || !ui_pad.view_can) return;
    ui_patch_import(mod, "Visual.dll", can, (void *)ui_pad_view_can);
    ui_patch_import(mod, "Visual.dll", proc, (void *)ui_pad_view_proc);
}

/* ---- the sheet of a draft ----
 * The wheel of JSheetView (sheetvw.dvx) asks its IJViewManip for the zoom level, multiplies it by 1.25 or 0.8 and passes it to Zoom,
 * then redraws. In a wheel message of ui_pad_camera, Zoom gets the level of the fingers instead, and the sheet is moved first. */

/* Solid Edge's Pan shifts the picture that is there and draws the edges that come into view, which does not look smooth when it is
 * done for every frame. Zoom draws all of it. Zooming out to half at one point and back at another moves the sheet by the distance
 * between the two, by whole pixels. If the level in between is not possible, Pan has to do. */
static LONG ui_pad_sheet_move(void *manip, int dx, int dy)
{
    double level, half = 0;
    POINT at = ui_pad.at;

    if (ui_pad_sheet.level(manip, &level) >= 0 && level > 0)
    {
        ScreenToClient(ui_pad.target, &at);
        if (ui_pad_sheet.zoom(manip, level / 2, at) >= 0 && ui_pad_sheet.level(manip, &half) >= 0 && fabs(half * 2 / level - 1) < 1e-9)
        {
            at.x -= dx;
            at.y -= dy;
            return ui_pad_sheet.zoom(manip, level, at);
        }
        ui_pad_sheet.zoom(manip, level, at);
    }
    return ui_pad_sheet.pan(manip, dx, dy);
}

static LONG WINAPI ui_pad_sheet_zoom(void *manip, double level, POINT at)
{
    LONG ret = S_OK;

    if (!ui_pad.moving || ui_pad.moved) return ui_pad_sheet.zoom(manip, level, at);
    ui_pad.moved = TRUE;
    if (ui_pad.px || ui_pad.py) ret = ui_pad_sheet_move(manip, ui_pad.px, ui_pad.py);
    if (ui_pad.factor != 1 && ui_pad_sheet.level(manip, &level) >= 0)
    {
        at = ui_pad.at;
        ScreenToClient(ui_pad.target, &at);
        ret = ui_pad_sheet.zoom(manip, level * ui_pad.factor, at);
    }
    return ret;
}

/* The function of mod that names itself with this text in its error messages, or NULL. */
static void *ui_pad_named(BYTE *mod, const IMAGE_NT_HEADERS *nt, const char *name)
{
    const IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    const IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    const RUNTIME_FUNCTION *f = (void *)(mod + dd->VirtualAddress);
    DWORD i, k, n = dd->Size / sizeof(*f), text = 0, len = (DWORD)strlen(name) + 1;

    for (i = 0; i < nt->FileHeader.NumberOfSections && !text; i++)
        if (!(s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) && s[i].Misc.VirtualSize > len)
            for (k = 0; k <= s[i].Misc.VirtualSize - len && !text; k++)
                if (mod[s[i].VirtualAddress + k] == *name && !memcmp(mod + s[i].VirtualAddress + k, name, len))
                    text = s[i].VirtualAddress + k;
    for (i = 0; text && i < n; i++)
        for (k = f[i].BeginAddress; k + 7 <= f[i].EndAddress; k++)
            if ((mod[k] & 0xfb) == 0x48 && mod[k + 1] == 0x8d && (mod[k + 2] & 0xc7) == 0x05 &&         /* lea reg, [rip + x] */
                k + 7 + *(INT32 *)(mod + k + 3) == text) return mod + f[i].BeginAddress;
    return NULL;
}

/* mod: sheetvw.dvx */
static void ui_pad_patch_sheet(HMODULE handle)
{
    BYTE *mod = (BYTE *)handle;
    const IMAGE_NT_HEADERS *nt;
    const IMAGE_SECTION_HEADER *s;
    void *level, *pan, *zoom;
    DWORD i, k, prot;

    if (!mod || !ui_pad.on || ui_pad_sheet.zoom) return;
    nt = (void *)(mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew);
    level = ui_pad_named(mod, nt, "JSheetView::IJViewManipPaperImp::GetZoomLevel");
    pan = ui_pad_named(mod, nt, "JSheetView::IJViewManipPaperImp::Pan");
    zoom = ui_pad_named(mod, nt, "JSheetView::IJViewManipPaperImp::Zoom");
    s = IMAGE_FIRST_SECTION(nt);
    for (i = 0; level && pan && zoom && i < nt->FileHeader.NumberOfSections; i++)
        for (k = 0; k + 24 <= s[i].Misc.VirtualSize; k += 8)
        {
            void **slot = (void **)(mod + s[i].VirtualAddress + k);
            if (slot[0] != level || slot[1] != pan || slot[2] != zoom) continue;         /* neighbours in the interface */
            if (!VirtualProtect(slot + 2, sizeof(*slot), PAGE_READWRITE, &prot)) return;
            ui_pad_sheet.level = (ui_pad_level_fn)level;
            ui_pad_sheet.pan = (ui_pad_pan_fn)pan;
            ui_pad_sheet.zoom = (ui_pad_to_level_fn)zoom;
            slot[2] = (void *)ui_pad_sheet_zoom;
            VirtualProtect(slot + 2, sizeof(*slot), prot, &prot);
            if (ui_pad.log) fprintf(stderr, "ui   trackpad: gestures for drafts are on\n");
            return;
        }
    if (ui_pad.log) fprintf(stderr, "ui   trackpad: sheetvw.dvx looks different, left alone\n");
}

static int ui_pad_choice(const char *text, int otherwise)
{
    if (!text || !*text) return otherwise;
    if (!_stricmp(text, "pan")) return UI_PAD_PAN;
    if (!_stricmp(text, "turn")) return UI_PAD_TURN;
    return UI_PAD_OFF;
}

#endif
