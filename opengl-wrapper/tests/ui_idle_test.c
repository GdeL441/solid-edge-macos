/* Checks ui_idle.h with a message loop like jengine's: the same windows get the refresh, no message is lost or late, and
 * the refresh that Gecko's messages no longer start comes once they stop. Then shows what the replacements save.
 * Run it with tests/run-ui-idle-test.sh. This program stands in for jengine.dll, stub functions for mfc140u.dll. */
#include "../ui_idle.h"
#include <stdio.h>

static int checks, failures;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double ms(LONGLONG t) { return t * 1e3 / ui_idle.freq; }

/* ---- what mfc140u.dll does ---- */
static HWND seen[8192];
static int n_seen;
static HWND kill_on_visit, victim;

static void *WINAPI mfc_permanent(HWND h) { return h && IsWindow(h) ? (void *)GetWindowLongPtrW(h, GWLP_USERDATA) : NULL; }
static LRESULT WINAPI mfc_callproc(void *wnd, HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)wnd; (void)msg; (void)wp; (void)lp;
    if (n_seen < 8192) seen[n_seen++] = h;
    if (h == kill_on_visit) { DestroyWindow(victim); kill_on_visit = NULL; }
    return 0;
}
static void WINAPI mfc_descendants(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, BOOL deep, BOOL perm)
{
    HWND h;
    for (h = GetTopWindow(hwnd); h; h = GetWindow(h, GW_HWNDNEXT))
    {
        void *w = mfc_permanent(h);
        if (w) mfc_callproc(w, h, msg, wp, lp);
        if (deep && GetTopWindow(h)) mfc_descendants(h, msg, wp, lp, deep, perm);
    }
}

/* ---- what jengine.dll does ---- */
static HWND main_wnd;
static int refreshes;
static __typeof__(&mfc_descendants) volatile p_desc = mfc_descendants;
static HWND (WINAPI *volatile p_GetWindow)(HWND, UINT) = GetWindow;

static __attribute__((noinline)) void refresh(void)
{
    HWND h;
    p_desc(main_wnd, UI_IDLE_WM_UPDATE, 1, 0, TRUE, TRUE);
    for (h = p_GetWindow(GetDesktopWindow(), GW_CHILD); h; h = p_GetWindow(h, GW_HWNDNEXT))
    {
        void *w = h == main_wnd ? NULL : mfc_permanent(h);
        if (w) mfc_callproc(w, h, 0, 0, 0);
    }
    refreshes++;
}

static BOOL (WINAPI *volatile p_Peek)(LPMSG, HWND, UINT, UINT, UINT) = PeekMessageW;
static BOOL (WINAPI *volatile p_Get)(LPMSG, HWND, UINT, UINT) = GetMessageW;
static int n_msgs;

static LRESULT dispatch(MSG *m) __attribute__((noinline));
static LRESULT dispatch(MSG *m)
{
    BOOL internal = ui_idle_internal(m, __builtin_return_address(0));
    LRESULT r = DispatchMessageW(m);
    if (internal) ui_idle_dispatched(m, __builtin_return_address(0));
    return r;
}

/* Runs until message WM_APP + 9 arrives. */
static __attribute__((noinline)) void loop(void)
{
    BOOL flag = TRUE;
    int count = 0;
    MSG m;
    for (;;)
    {
        while (flag && !p_Peek(&m, NULL, 0, 0, PM_NOREMOVE))
        {
            if (count == 1000) refresh();
            if (++count > 10000) flag = FALSE;
        }
        do
        {
            if (!p_Get(&m, NULL, 0, 0)) return;
            n_msgs++;
            if (m.message == WM_APP + 9) return;
            dispatch(&m);
            if (m.message != UI_IDLE_NO_IDLE && m.message != WM_TIMER && m.message != WM_PAINT && m.message != WM_MOUSEMOVE)
            {
                count = 0;
                flag = TRUE;
            }
        } while (p_Peek(&m, NULL, 0, 0, PM_NOREMOVE));
    }
}

static HWND gecko;
static LONG64 got_at;
static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_APP + 1) got_at = ui_idle_now();
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND make(const WCHAR *cls, HWND parent, DWORD style, BOOL perm)
{
    HWND h = CreateWindowExW(0, cls, L"", style, 0, 0, 50, 50, parent, NULL, GetModuleHandleW(NULL), NULL);
    if (perm) SetWindowLongPtrW(h, GWLP_USERDATA, 1);
    return h;
}

struct step { DWORD wait; HWND h; UINT msg; };
static DWORD WINAPI poster(void *arg)
{
    const struct step *s = arg;
    for (; s->h; s++) { Sleep(s->wait); PostMessageW(s->h, s->msg, 0, 0); }
    return 0;
}
static int run(const struct step *s)
{
    HANDLE t = CreateThread(NULL, 0, poster, (void *)s, 0, NULL);
    refreshes = n_msgs = 0;
    loop();
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return refreshes;
}

static int cmp(const void *a, const void *b) { return memcmp(a, b, sizeof(HWND)); }
static HWND ref[8192];

static void use(BOOL on)
{
    p_desc = on ? ui_idle_SendMessageToDescendants : mfc_descendants;
    p_GetWindow = on ? ui_idle_GetWindow : GetWindow;
    p_Peek = on ? ui_idle_PeekMessageW : PeekMessageW;
    p_Get = on ? ui_idle_GetMessageW : GetMessageW;
    ui_idle.quiet = ui_idle.peek = ui_idle.walk = on;
    ui_idle.owed = 0;
}

int main(void)
{
    WNDCLASSW wc = { 0 };
    LARGE_INTEGER f;
    HWND panel = NULL, h;
    LONGLONG t, slow, fast;
    int i, n_ref;

    setvbuf(stdout, NULL, _IONBF, 0);
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"plain"; RegisterClassW(&wc);
    wc.lpszClassName = L"nsAppShell:EventWindowClass"; RegisterClassW(&wc);

    QueryPerformanceFrequency(&f);
    ui_idle.freq = f.QuadPart;
    ui_idle.mod = (BYTE *)GetModuleHandleW(NULL);
    ui_idle.size = ((IMAGE_NT_HEADERS *)(ui_idle.mod + ((IMAGE_DOS_HEADER *)ui_idle.mod)->e_lfanew))->OptionalHeader.SizeOfImage;
    ui_idle.tid = GetCurrentThreadId();
    ui_idle.PeekMessageW = PeekMessageW;
    ui_idle.GetMessageW = GetMessageW;
    ui_idle.GetWindow = GetWindow;
    ui_idle.descendants = mfc_descendants;
    ui_idle.permanent = mfc_permanent;
    ui_idle.callproc = mfc_callproc;

    main_wnd = make(L"plain", NULL, WS_OVERLAPPEDWINDOW, TRUE);
    gecko = make(L"nsAppShell:EventWindowClass", NULL, WS_POPUP, FALSE);
    for (i = 0; i < 400; i++)
    {
        h = make(L"plain", i % 10 && panel ? panel : main_wnd, WS_CHILD, i % 3 != 0);
        if (i % 10 == 0) panel = h;
    }
    for (i = 0; i < 20; i++) make(L"plain", main_wnd, WS_POPUP, i % 2);

    /* the same windows, in whatever order */
    use(FALSE); n_seen = 0; t = ui_idle_now(); refresh(); slow = ui_idle_now() - t;
    n_ref = n_seen; memcpy(ref, seen, sizeof(ref));
    use(TRUE); n_seen = 0; t = ui_idle_now(); refresh(); fast = ui_idle_now() - t;
    CHECK(n_ref > 250, "only %d windows in the reference", n_ref);
    CHECK(n_seen == n_ref, "%d windows instead of %d", n_seen, n_ref);
    qsort(ref, n_ref, sizeof(HWND), cmp); qsort(seen, n_seen, sizeof(HWND), cmp);
    CHECK(!memcmp(ref, seen, n_ref * sizeof(HWND)), "other windows");
    CHECK(ui_idle.updates == 1 && ui_idle.windows >= 400, "the fast way was not used");
    CHECK(!ui_idle.walk_fn, "walk not finished");
    printf("refresh of %d windows: %.2f ms before, %.2f ms after\n", n_ref, ms(slow), ms(fast));

    /* GetWindow for anybody else stays the real one */
    CHECK(p_GetWindow(GetDesktopWindow(), GW_CHILD) == GetWindow(GetDesktopWindow(), GW_CHILD), "first window");
    for (i = 0, h = GetWindow(GetDesktopWindow(), GW_CHILD); h && i < 100; h = GetWindow(h, GW_HWNDNEXT), i++)
        CHECK(p_GetWindow(h, GW_HWNDNEXT) == GetWindow(h, GW_HWNDNEXT) && p_GetWindow(h, GW_OWNER) == GetWindow(h, GW_OWNER), "window %d", i);

    /* a window that disappears in the middle of it */
    victim = make(L"plain", main_wnd, WS_CHILD, TRUE);
    SetWindowPos(victim, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    kill_on_visit = GetTopWindow(main_wnd);
    while (kill_on_visit && !mfc_permanent(kill_on_visit)) kill_on_visit = GetWindow(kill_on_visit, GW_HWNDNEXT);
    n_seen = 0; refresh();
    CHECK(n_seen == n_ref, "%d windows instead of %d after one was destroyed", n_seen, n_ref);
    for (i = 0; i < n_seen; i++) CHECK(seen[i] != victim, "visited a destroyed window");

    /* a frame without children */
    h = main_wnd; main_wnd = make(L"plain", NULL, WS_POPUP, FALSE); n_seen = 0; refresh(); 
    CHECK(n_seen > 0, "nothing visited without children"); DestroyWindow(main_wnd); main_wnd = h;

    {
        const struct step key[] = { { 50, main_wnd, WM_APP + 1 }, { 400, main_wnd, WM_APP + 9 }, { 0 } };
        const struct step gk[] = { { 50, gecko, WM_APP + 1 }, { 60, gecko, WM_APP + 1 }, { 60, gecko, WM_APP + 1 }, { 60, gecko, WM_APP + 1 },
                                   { 100, main_wnd, WM_APP + 9 }, { 0 } };
        const struct step gk_quiet[] = { { 50, gecko, WM_APP + 1 }, { 60, gecko, WM_APP + 1 }, { 700, main_wnd, WM_APP + 9 }, { 0 } };
        const struct step mix[] = { { 50, gecko, WM_APP + 1 }, { 30, main_wnd, WM_APP + 1 }, { 120, main_wnd, WM_APP + 9 }, { 0 } };
        int before;

        run(key);    /* the state at the start does not matter */
        for (i = 0; i < 2; i++)
        {
            use(i);
            CHECK(run(key) >= 1, "%d: no refresh after a message", i);
            CHECK(n_msgs == 2, "%d: %d messages instead of 2", i, n_msgs);
            CHECK(run(mix) >= 1, "%d: no refresh after a message among Gecko's", i);
            before = run(gk);
            CHECK(n_msgs >= 5, "%d: Gecko's messages got lost (%d)", i, n_msgs);
            /* the pass left over from the previous run's last message may count once */
            if (i) CHECK(before <= 1, "%d refreshes for Gecko's messages", before);
            else CHECK(before >= 3, "only %d refreshes in the reference", before);
            printf("4 Gecko messages: %d refreshes\n", before);
            ui_idle.late = 0;
            run(gk_quiet);
            if (i) CHECK(ui_idle.late == 1, "%ld late refreshes instead of 1", ui_idle.late);
        }
    }

    /* idle steps, and how late a message is noticed during them */
    {
        MSG m;
        for (i = 0; i < 2; i++)
        {
            int k;
            use(i);
            t = ui_idle_now();
            for (k = 0; k < 1000; k++) p_Peek(&m, NULL, 0, 0, PM_NOREMOVE);
            printf("1000 idle steps: %.2f ms %s\n", ms(ui_idle_now() - t), i ? "after" : "before");
        }
        for (i = 0; i < 50; i++)
        {
            while (p_Peek(&m, NULL, 0, 0, PM_NOREMOVE)) PeekMessageW(&m, NULL, 0, 0, PM_REMOVE);
            PostMessageW(main_wnd, WM_APP + 2, 0, 0);
            t = ui_idle_now();
            while (!p_Peek(&m, NULL, 0, 0, PM_NOREMOVE) && ms(ui_idle_now() - t) < 50) ;
            CHECK(ms(ui_idle_now() - t) < 10 && m.message == WM_APP + 2, "message noticed after %.2f ms", ms(ui_idle_now() - t));
            PeekMessageW(&m, NULL, 0, 0, PM_REMOVE);
        }
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
