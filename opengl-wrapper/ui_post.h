/* The copy of the 3D view that nobody sees (docs/ui-idle.md). Included by memdc_gl.c and tests/ui_post_test.c.
 *
 * After each redraw render.dll reads the whole view back from the graphics card and paints it on the window with BitBlt,
 * so that GDI has the picture too. On the Mac the view is a layer above those pixels. The read waits for the card and takes
 * 8 ms on a Retina screen, the BitBlt 2.5 ms, about half of a redraw when the highlight changes.
 *
 * The first copy of a view is made as before. It shows which function of render.dll does this: one that reads the whole
 * view and then paints just that. From then on its two calls do nothing and one copy follows when the message loop has had
 * nothing to do for UI_POST_QUIET_MS. */
#ifndef UI_POST_H
#define UI_POST_H

#include <windows.h>
#include <string.h>

#define UI_POST_QUIET_MS 150
#define UI_POST_VIEWS    4      /* a sketch in a part draws two in turn */

typedef struct
{
    HDC dc;                     /* NULL: free */
    void *rc;
    int w, h;
    BOOL due;
    DWORD since;
    LONG order;                 /* of the copies left out: a clock tick is too long to tell */
} ui_post_view;

static struct
{
    BOOL on;
    BYTE *mod;                  /* render.dll */
    DWORD size;
    BOOL (WINAPI *BitBlt)(HDC, int, int, int, int, HDC, int, int, DWORD);

    DWORD seen_fn, fn;          /* the function that last read a whole view, and the one known to paint it afterwards */
    HDC seen_dc;
    int seen_w, seen_h;
    void *seen_rc;

    ui_post_view view[UI_POST_VIEWS];   /* those that have their first copy */
    ui_post_view *skip_blt;     /* the read of this one was left out, the BitBlt is next */
    LONG skipped, late;
} ui_post = { TRUE };

static DWORD ui_post_function(const void *caller)
{
    ULONG64 base;
    RUNTIME_FUNCTION *rf;
    if (!ui_post.mod || (SIZE_T)((const BYTE *)caller - ui_post.mod) >= ui_post.size) return 0;
    rf = RtlLookupFunctionEntry((ULONG64)caller, &base, NULL);
    return rf ? rf->BeginAddress : 0;
}

static ui_post_view *ui_post_find(HDC dc, void *rc)
{
    int i;
    for (i = 0; i < UI_POST_VIEWS; i++)
        if (ui_post.view[i].dc && ui_post.view[i].dc == dc && ui_post.view[i].rc == rc) return &ui_post.view[i];
    return NULL;
}

/* Views in the same window share its pixels, so a copy that is newer makes the older ones needless. */
static void ui_post_newest(HDC dc)
{
    HWND wnd = NULL;
    int i;
    for (i = 0; i < UI_POST_VIEWS; i++)
    {
        ui_post_view *v = &ui_post.view[i];
        if (!v->due) continue;
        if (!wnd) wnd = WindowFromDC(dc);
        if (v->dc == dc || (wnd && WindowFromDC(v->dc) == wnd)) v->due = FALSE;
    }
}

/* A read of w x h pixels from 0,0 as BGR bytes, dc and rc current. TRUE: leave it out. can_wait: there is a message loop
 * that will make the late copy. */
static BOOL ui_post_read(const void *caller, HDC dc, void *rc, int w, int h, BOOL can_wait)
{
    DWORD fn = ui_post.on && dc && rc && w >= 64 && h >= 64 ? ui_post_function(caller) : 0;

    ui_post_view *v;

    ui_post.skip_blt = NULL;
    ui_post.seen_fn = 0;
    if (!fn) return FALSE;
    if (can_wait && fn == ui_post.fn && (v = ui_post_find(dc, rc)) && w == v->w && h == v->h)
    {
        ui_post.skip_blt = v;
        ui_post.seen_fn = fn;
        return TRUE;
    }
    ui_post.seen_fn = fn;
    ui_post.seen_dc = dc;
    ui_post.seen_rc = rc;
    ui_post.seen_w = w;
    ui_post.seen_h = h;
    return FALSE;
}

static BOOL WINAPI ui_post_BitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop)
{
    DWORD fn = ui_post.seen_fn ? ui_post_function(__builtin_return_address(0)) : 0;

    if (fn && fn == ui_post.seen_fn)
    {
        /* render.dll reads rows of a multiple of 4 pixels */
        BOOL whole = !x && !y && !sx && !sy && rop == SRCCOPY;
        ui_post.seen_fn = 0;
        if (ui_post.skip_blt)
        {
            ui_post.skip_blt->due = TRUE;
            ui_post.skip_blt->since = GetTickCount();
            ui_post.skip_blt->order = ++ui_post.skipped;
            ui_post.skip_blt = NULL;
            return TRUE;
        }
        if (whole && dst == ui_post.seen_dc && h == ui_post.seen_h && ((w + 3) & ~3) == ui_post.seen_w)
        {
            ui_post_view *v = ui_post_find(dst, ui_post.seen_rc);
            int i;
            ui_post_newest(dst);
            for (i = 0; i < UI_POST_VIEWS && !v; i++) if (!ui_post.view[i].dc) v = &ui_post.view[i];
            for (i = 0; i < UI_POST_VIEWS && !v; i++) if (!ui_post.view[i].due) v = &ui_post.view[i];
            ui_post.fn = fn;
            if (v)
            {
                ui_post_view n = { dst, ui_post.seen_rc, ui_post.seen_w, ui_post.seen_h, FALSE, 0, 0 };
                *v = n;
            }
        }
    }
    return ui_post.BitBlt(dst, x, y, w, h, src, sx, sy, rop);
}

/* The context is about to be deleted. */
static void ui_post_forget(void *rc)
{
    int i;
    for (i = 0; i < UI_POST_VIEWS; i++)
        if (ui_post.view[i].rc == rc) memset(&ui_post.view[i], 0, sizeof(ui_post.view[i]));
    ui_post.skip_blt = NULL;
}

/* How long the message loop may wait before the late copy, INFINITE if there is none to make. */
static DWORD ui_post_wait(void)
{
    DWORD wait = INFINITE, now = GetTickCount();
    int i;
    for (i = 0; i < UI_POST_VIEWS; i++)
    {
        DWORD gone = now - ui_post.view[i].since, left = gone < UI_POST_QUIET_MS ? UI_POST_QUIET_MS - gone : 0;
        if (!ui_post.view[i].due) continue;
        if (wait == INFINITE || left > wait) wait = left;   /* quiet means that none of them was drawn lately */
    }
    return wait;
}

/* The next view to copy now, the one drawn last first. It is no longer due, nor are others in its window. */
static ui_post_view *ui_post_next(void)
{
    ui_post_view *v = NULL;
    int i;
    for (i = 0; i < UI_POST_VIEWS; i++)
        if (ui_post.view[i].due && (!v || ui_post.view[i].order > v->order)) v = &ui_post.view[i];
    if (v)
    {
        v->due = FALSE;
        ui_post_newest(v->dc);
    }
    return v;
}

#endif
