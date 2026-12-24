/* Tests ui_post.h: only the function that reads a whole view and paints just that is skipped, from its second time on, and
 * a late copy follows when the message loop is quiet. This program stands in for render.dll. */
#include "../ui_idle.h"
#include "../ui_post.h"
#include <stdio.h>

static int failed, checks, real_reads, real_blts, late;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static BOOL WINAPI fake_BitBlt(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, DWORD r) { real_blts++; return TRUE; }
static BOOL (WINAPI *volatile blt)(HDC, int, int, int, int, HDC, int, int, DWORD) = ui_post_BitBlt;
static BOOL can_wait = TRUE;

static __attribute__((noinline)) void read_pixels(HDC dc, void *rc, int w, int h)
{ if (!ui_post_read(__builtin_return_address(0), dc, rc, w, h, can_wait)) real_reads++; }
static void (*volatile p_read)(HDC, void *, int, int) = read_pixels;

/* render.dll's function, one that keeps what it reads (a picture for a file), and one that paints something else */
static __attribute__((noinline)) void post(HDC dc, void *rc, int w, int h)
{ p_read(dc, rc, (w + 3) & ~3, h); blt(dc, 0, 0, w, h, (HDC)1, 0, 0, SRCCOPY); real_blts += 0; }
static __attribute__((noinline)) void picture(HDC dc, void *rc, int w, int h)
{ p_read(dc, rc, w, h); checks += 0; }
static __attribute__((noinline)) void part(HDC dc, void *rc, int w, int h)
{ p_read(dc, rc, w, h); blt(dc, 5, 5, 20, 20, (HDC)1, 0, 0, SRCCOPY); checks += 0; }

static void do_late(void) { late++; while (ui_post_next()) ; }
static int due(void) { int i, n = 0; for (i = 0; i < UI_POST_VIEWS; i++) n += ui_post.view[i].due; return n; }
#define COUNTS(r, b) CHECK(real_reads == (r) && real_blts == (b)); real_reads = real_blts = 0

int main(void)
{
    HDC a = (HDC)0x10, b = (HDC)0x20;
    void *rc = (void *)0x30, *rc2 = (void *)0x40;
    HDC own = GetDC(CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 50, 50, NULL, NULL, NULL, NULL));
    ui_post_view *v;
    MSG m;
    DWORD t0;
    int i;

    ui_post.BitBlt = fake_BitBlt;
    ui_post.mod = (BYTE *)GetModuleHandleW(NULL);
    ui_post.size = ((IMAGE_NT_HEADERS *)(ui_post.mod + ((IMAGE_DOS_HEADER *)ui_post.mod)->e_lfanew))->OptionalHeader.SizeOfImage;

    picture(a, rc, 800, 600); picture(a, rc, 800, 600); COUNTS(2, 0);
    part(a, rc, 800, 600); part(a, rc, 800, 600); COUNTS(2, 2);
    post(a, rc, 798, 600); COUNTS(1, 1);                        /* the first one is made */
    CHECK(ui_post_wait() == INFINITE);
    for (i = 0; i < 10; i++) post(a, rc, 798, 600);
    COUNTS(0, 0);
    CHECK(due() == 1 && ui_post.skipped == 10);
    CHECK(ui_post_wait() > 0 && ui_post_wait() <= UI_POST_QUIET_MS);
    picture(a, rc, 800, 600); part(a, rc, 800, 600); COUNTS(2, 1);
    /* another view, while the first still waits: one real copy, then the two in turn without any */
    post(b, rc, 798, 600); COUNTS(1, 1);
    CHECK(due() == 1);
    for (i = 0; i < 5; i++) { post(b, rc, 798, 600); post(a, rc, 798, 600); }
    COUNTS(0, 0);
    CHECK(due() == 2);
    CHECK((v = ui_post_next()) && v->dc == a);                  /* the one drawn last first */
    CHECK((v = ui_post_next()) && v->dc == b);
    CHECK(!ui_post_next());
    /* two contexts in one window: the newest copy is enough */
    post(own, rc, 800, 600); post(own, rc2, 800, 600); COUNTS(2, 2);
    post(own, rc, 800, 600); post(own, rc2, 800, 600); COUNTS(0, 0);
    CHECK((v = ui_post_next()) && v->rc == rc2 && !ui_post_next());
    post(own, rc, 800, 600); post(own, rc2, 1000, 600); COUNTS(1, 1);
    CHECK(due() == 0);
    ui_post_forget(rc2);
    CHECK(!ui_post_find(own, rc2) && ui_post_find(own, rc));
    post(own, rc2, 800, 600);
    for (i = 0; i < 6; i++) { post((HDC)(0x100 + i * 16LL), rc, 800, 600); CHECK(ui_post_find((HDC)(0x100 + i * 16LL), rc) != NULL); }
    memset(ui_post.view, 0, sizeof(ui_post.view)); real_reads = real_blts = 0;
    post(a, rc, 798, 600); post(a, rc, 798, 600); COUNTS(1, 1);
    post(a, rc, 1000, 600); COUNTS(1, 1);                       /* a new size */
    CHECK(!due());
    post(a, rc, 1000, 600); COUNTS(0, 0);
    can_wait = FALSE; post(a, rc, 1000, 600); COUNTS(1, 1); can_wait = TRUE;
    CHECK(!due());
    post(a, rc, 1000, 600);
    ui_post_forget(rc);
    CHECK(!due());
    post(a, rc, 1000, 600); COUNTS(1, 1);

    /* the message loop */
    ui_idle.GetMessageW = GetMessageW;
    ui_idle.PeekMessageW = PeekMessageW;
    ui_idle.tid = GetCurrentThreadId();
    ui_idle_late_wait = ui_post_wait;
    ui_idle_late = do_late;
    PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE);
    post(a, rc, 1000, 600);
    PostThreadMessageW(ui_idle.tid, WM_APP, 0, 0);
    t0 = GetTickCount();
    CHECK(ui_idle_GetMessageW(&m, NULL, 0, 0) && m.message == WM_APP && !late && GetTickCount() - t0 < 100);
    SetTimer(NULL, 0, 400, NULL);
    t0 = GetTickCount();
    CHECK(ui_idle_GetMessageW(&m, NULL, 0, 0) && m.message == WM_TIMER && late == 1 && GetTickCount() - t0 >= 300);
    CHECK(ui_idle_GetMessageW(&m, NULL, 0, 0) && late == 1);

    ui_post.on = FALSE;
    real_reads = real_blts = 0;
    post(a, rc, 1000, 600); post(a, rc, 1000, 600); COUNTS(2, 2);
    printf("ui_post_test: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
