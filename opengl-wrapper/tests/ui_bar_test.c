/* Checks ui_bar.h: a click in a view puts off the layout of the command bar until something else has been painted, and nothing
 * can come between that needs the layout. Run it with tests/run-ui-idle-test.sh. */
#include "../ui_bar.h"

static int failures, laid_out, direct, destructs, focused;
static BYTE focus_view;
static HWND view, other, hidden, bar, in_bar;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

static void WINAPI resume(void) { laid_out++; }
static void WINAPI destructor(BYTE *self) { direct++; if (*self) laid_out++; }
static HWND WINAPI set_focus(HWND h) { (void)h; focused = laid_out; return NULL; }

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    BYTE held = 1, not_held = 0;
    if (m == WM_LBUTTONDOWN)
    {
        int i;
        for (i = 0; i < destructs; i++) ui_bar_destructor(&held);
        ui_bar_destructor(&not_held);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void run(HWND h, UINT m)
{
    MSG msg = { h, m };
    int before = ui_bar_begin(&msg);
    DispatchMessageW(&msg);
    ui_bar_end(before);
}

static void click(HWND h, int n) { laid_out = direct = 0; destructs = n; run(h, WM_LBUTTONDOWN); }
static void drain(void) { MSG m; while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }

int main(void)
{
    WNDCLASSW wc = { 0 };
    UINT now[] = { WM_KEYDOWN, WM_CHAR, WM_COMMAND, WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_NCLBUTTONDOWN };
    UINT wait[] = { WM_PAINT, WM_LBUTTONUP, WM_MOUSEMOVE, WM_TIMER, WM_USER + 1 };
    int i;

    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"Jupiter 3D View";
    RegisterClassW(&wc);
    view = CreateWindowW(L"Jupiter 3D View", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    wc.lpszClassName = L"other";
    RegisterClassW(&wc);
    other = CreateWindowW(L"other", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    hidden = CreateWindowW(L"other", L"", WS_CHILD, 0, 0, 10, 10, other, NULL, NULL, NULL);
    wc.lpszClassName = L"XTPTaskPanel";
    RegisterClassW(&wc);
    bar = CreateWindowW(L"XTPTaskPanel", L"", WS_CHILD, 0, 0, 10, 10, other, NULL, NULL, NULL);
    in_bar = CreateWindowW(L"other", L"", WS_CHILD, 0, 0, 10, 10, bar, NULL, NULL, NULL);
    ui_bar.destructor = destructor;
    ui_bar.focus_view = &focus_view;
    ui_bar.SetFocus = set_focus;
    ui_idle.tid = GetCurrentThreadId();
    ui_bar.resume = resume;
    drain();

    click(other, 1);
    CHECK(laid_out == 1 && direct == 2 && !ui_bar.owed);         /* a click elsewhere: as before */
    click(view, 2);
    CHECK(laid_out == 0 && direct == 1 && ui_bar.owed == 2);     /* one that held nothing back is not counted */
    for (i = 0; i < 5; i++) { run(view, wait[i]); CHECK(laid_out == 0); }
    PostMessageW(view, WM_USER, 0, 0);
    ui_bar_idle();
    CHECK(laid_out == 0);                                        /* something is still waiting */
    drain();
    ui_bar_idle();
    CHECK(laid_out == 2 && !ui_bar.owed);
    ui_bar_idle();
    CHECK(laid_out == 2);
    for (i = 0; i < 6; i++)
    {
        click(view, 1);
        destructs = 0;
        run(other, now[i]);
        CHECK(laid_out == 1 && !ui_bar.owed);
    }
    click(view, 1);
    Sleep(UI_BAR_LATEST_MS + 30);
    run(view, WM_PAINT);
    CHECK(laid_out == 0);
    run(view, WM_MOUSEMOVE);                                     /* the mouse never stops: in time all the same */
    CHECK(laid_out == 1);

    click(view, 1);
    focused = -1;
    ui_bar_SetFocus(hidden);
    CHECK(focused == 0 && laid_out == 0 && ui_bar.owed);         /* a field of the size box: the layout can wait */
    focused = -1;
    ui_bar_SetFocus(in_bar);
    CHECK(focused == 1 && laid_out == 1 && !ui_bar.owed);        /* one of the command bar is laid out first */
    click(view, 1);
    focus_view = 1;
    ui_bar.focus = other;                                        /* the focus has moved since */
    drain();
    ui_bar_idle();
    CHECK(laid_out == 1 && !focus_view);
    click(view, 1);
    focus_view = 1;
    drain();
    ui_bar_idle();
    CHECK(laid_out == 1 && focus_view);
    ui_bar.on = FALSE;
    click(view, 1);
    CHECK(laid_out == 1 && direct == 2);

    printf("ui_bar: %d failed\n", failures);
    return failures != 0;
}
