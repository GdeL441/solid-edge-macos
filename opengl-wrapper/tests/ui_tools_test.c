/* Checks ui_tools.h: a short timer that every mouse move restarts still fires while the mouse moves, and a window in the
 * work area counts as on the screen. Run it with tests/run-ui-idle-test.sh. */
#include "../ui_tools.h"

static int failures, fired, fired_long, mode, wait_ms = 15;
static BOOL lets_run;
static HWND wnd;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

enum { RESTART, KILL_ONLY, KILL_THEN_KILL };

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_MOUSEMOVE)
    {
        ui_tools_KillTimer(h, 1);
        if (mode == KILL_THEN_KILL) CHECK(!ui_tools_KillTimer(h, 1));
        if (mode == RESTART) CHECK(ui_tools_SetTimer(h, 1, wait_ms, NULL));
        ui_tools_KillTimer(h, 2);
        ui_tools_SetTimer(h, 2, 100, NULL);
        return 0;
    }
    if (m == WM_TIMER)
    {
        if (w == 1) { fired++; if (!lets_run) ui_tools_KillTimer(h, 1); }
        if (w == 2) { fired_long++; ui_tools_KillTimer(h, 2); }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void dispatch(MSG *msg)
{
    BOOL before = ui_tools_begin(msg);
    DispatchMessageW(msg);
    ui_tools_end(before);
}

/* a mouse move every 8 ms for ms, or none */
static void run(DWORD ms, BOOL moves)
{
    DWORD start = GetTickCount(), next = start;
    MSG msg;
    fired = fired_long = 0;
    while (GetTickCount() - start < ms)
    {
        if (moves && (int)(GetTickCount() - next) >= 0) { next += 8; PostMessageW(wnd, WM_MOUSEMOVE, 0, next & 0xffff); }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) dispatch(&msg);
        Sleep(1);
    }
}

static bool answer;
static bool WINAPI said(RECT *rc, bool whole) { (void)rc; (void)whole; return answer; }

int main(void)
{
    WNDCLASSW wc = { 0 };
    MONITORINFO mi = { sizeof(mi) };
    RECT rc, a = { 0, 0, 1000, 800 }, b = { 0, 25, 1000, 720 }, d;
    int plain;

    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"tools";
    RegisterClassW(&wc);
    wnd = CreateWindowW(L"tools", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    ui_tools.SetTimer = SetTimer;
    ui_tools.KillTimer = KillTimer;
    ui_idle.tid = GetCurrentThreadId();

    ui_tools.timers = FALSE;
    run(1000, TRUE);
    plain = fired;
    ui_tools.timers = TRUE;
    run(200, FALSE);                                     /* let the last one fire */
    run(1000, TRUE);
    printf("15 ms timer during 1 s of mouse moves: fired %d times before, %d times now\n", plain, fired);
    CHECK(plain <= 5);
    CHECK(fired >= 20);
    CHECK(fired_long <= 2);                              /* still waits for the mouse to rest */
    run(200, FALSE);
    CHECK(fired <= 1 && fired_long == 1);                /* once after the last move, then no more */
    run(200, FALSE);
    CHECK(!fired && !fired_long);

    for (wait_ms = 30; wait_ms <= 40; wait_ms += 10)     /* sketch commands and the measure tool */
    {
        run(200, FALSE);
        run(1000, TRUE);
        printf("%d ms timer: fired %d times\n", wait_ms, fired);
        CHECK(fired >= 20);
        run(200, FALSE);
        CHECK(fired <= 1);
    }
    wait_ms = 50;                                        /* one that is not killed goes on at its own pace */
    lets_run = TRUE;
    { MSG m = { wnd, WM_MOUSEMOVE }; dispatch(&m); }
    run(1000, FALSE);
    printf("50 ms timer that runs on: fired %d times in 1 s\n", fired);
    CHECK(fired >= 12 && fired <= 23);
    lets_run = FALSE;
    ui_tools_KillTimer(wnd, 1);
    wait_ms = 15;
    CHECK(ui_tools_has_commands(L"partDcx.dll", 11) && ui_tools_has_commands(L"i2d.dcx", 7) &&
          ui_tools_has_commands(L"VWCMDS.DCX", 10) && !ui_tools_has_commands(L"control.dll", 11));

    mode = KILL_ONLY;                                    /* a kill that nothing takes back is carried out */
    ui_tools_SetTimer(wnd, 1, 15, NULL);
    SendMessageW(wnd, WM_NULL, 0, 0);
    { MSG m = { wnd, WM_MOUSEMOVE }; dispatch(&m); }
    run(100, FALSE);
    CHECK(!fired);
    CHECK(!ui_tools_find(wnd, 1));
    mode = KILL_THEN_KILL;
    ui_tools_SetTimer(wnd, 1, 15, NULL);
    { MSG m = { wnd, WM_MOUSEMOVE }; dispatch(&m); }
    run(100, FALSE);
    CHECK(!fired);
    CHECK(ui_tools_SetTimer(wnd, 1, 15, NULL) && ui_tools_KillTimer(wnd, 1));     /* outside a mouse move, at once */
    run(100, FALSE);
    CHECK(!fired);

    mode = RESTART;                                      /* the window is gone, its record must not block a new timer */
    ui_tools_SetTimer(wnd, 1, 15, NULL);
    KillTimer(wnd, 1);
    Sleep(UI_TOOLS_STALE_MS + 50);
    { MSG m = { wnd, WM_MOUSEMOVE }; dispatch(&m); }
    run(100, FALSE);
    CHECK(fired == 1);

    /* what control.dll works with when there is a menu bar and a Dock */
    CHECK(SubtractRect(&d, &a, &b) && EqualRect(&d, &a));

    ui_tools.IsWindowRectOnScreen = said;
    GetMonitorInfoW(MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    rc.left = (mi.rcWork.left + mi.rcWork.right) / 2 - 50; rc.right = rc.left + 100;
    rc.top = (mi.rcWork.top + mi.rcWork.bottom) / 2 - 50; rc.bottom = rc.top + 100;
    CHECK(ui_tools_IsWindowRectOnScreen(&rc, false));
    CHECK(!ui_tools_IsWindowRectOnScreen(&rc, true));
    OffsetRect(&rc, 100000, 0);
    CHECK(!ui_tools_IsWindowRectOnScreen(&rc, false));
    answer = true;
    CHECK(ui_tools_IsWindowRectOnScreen(&rc, false));

    printf("%s: %d failed\n", failures ? "FAILED" : "OK", failures);
    return failures != 0;
}
