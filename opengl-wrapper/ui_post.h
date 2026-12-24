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

#define UI_POST_QUIET_MS 150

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

    HDC dc;                     /* the view that has its first copy */
    void *rc;
    int w, h;
    BOOL skip_blt;              /* the read was left out, the BitBlt is next */
    BOOL due;
    DWORD since;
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

/* A read of w x h pixels from 0,0 as BGR bytes, dc and rc current. TRUE: leave it out. can_wait: there is a message loop
 * that will make the late copy. */
static BOOL ui_post_read(const void *caller, HDC dc, void *rc, int w, int h, BOOL can_wait)
{
    DWORD fn = ui_post.on && dc && rc && w >= 64 && h >= 64 ? ui_post_function(caller) : 0;

    ui_post.skip_blt = FALSE;
    ui_post.seen_fn = 0;
    if (!fn) return FALSE;
    if (can_wait && fn == ui_post.fn && dc == ui_post.dc && rc == ui_post.rc && w == ui_post.w && h == ui_post.h)
    {
        ui_post.skip_blt = TRUE;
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
            ui_post.skip_blt = FALSE;
            ui_post.due = TRUE;
            ui_post.since = GetTickCount();
            ui_post.skipped++;
            return TRUE;
        }
        if (whole && dst == ui_post.seen_dc && h == ui_post.seen_h && ((w + 3) & ~3) == ui_post.seen_w)
        {
            if (!ui_post.due || dst == ui_post.dc)
            {
                ui_post.fn = fn;
                ui_post.dc = dst;
                ui_post.rc = ui_post.seen_rc;
                ui_post.w = ui_post.seen_w;
                ui_post.h = ui_post.seen_h;
                ui_post.due = FALSE;
            }
        }
    }
    return ui_post.BitBlt(dst, x, y, w, h, src, sx, sy, rop);
}

/* The context is about to be deleted. */
static void ui_post_forget(void *rc)
{
    if (rc != ui_post.rc) return;
    ui_post.rc = NULL;
    ui_post.dc = NULL;
    ui_post.due = FALSE;
}

/* How long the message loop may wait before the late copy, INFINITE if there is none to make. */
static DWORD ui_post_wait(void)
{
    DWORD gone = GetTickCount() - ui_post.since;
    if (!ui_post.due) return INFINITE;
    return gone < UI_POST_QUIET_MS ? UI_POST_QUIET_MS - gone : 0;
}

#endif
