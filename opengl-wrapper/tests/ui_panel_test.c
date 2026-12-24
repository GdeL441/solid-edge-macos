/* Checks ui_panel.h with windows built like the command bar: while a group is added or removed the old picture stays, and
 * the panel is painted once, at its new height. Run it with tests/run-ui-idle-test.sh. */
#include "../ui_panel.h"

static int failures, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

#define WIDTH 200
#define OLD_H 120
#define NEW_H 160

static BYTE bar[0x800];
static HWND mini, dialog, panel, button, hidden;
static UINT resize_msg, glyph_msg;
static int paints, first_height, height, wrong, post_resize = 1;
static COLORREF color;                  /* of the content now */

static void fill(HWND h, HDC dc, COLORREF c)
{
    RECT rc;
    HBRUSH b = CreateSolidBrush(c);
    GetClientRect(h, &rc);
    FillRect(dc, &rc, b);
    DeleteObject(b);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT && (h == panel || h == button))
    {
        PAINTSTRUCT ps;
        RECT rc;
        BeginPaint(h, &ps);
        fill(h, ps.hdc, color);
        EndPaint(h, &ps);
        if (h == panel)
        {
            GetClientRect(h, &rc);
            if (!paints++) first_height = rc.bottom;
        }
        return 0;
    }
    if (m == WM_SIZE && h == mini) MoveWindow(dialog, 0, 0, LOWORD(l), HIWORD(l), TRUE);
    if (m == WM_SIZE && h == dialog)
    {
        MoveWindow(panel, 0, 0, LOWORD(l), HIWORD(l), TRUE);
        UpdateWindow(panel);
    }
    if (h == mini && resize_msg && m == resize_msg)
    {
        SetWindowPos(mini, NULL, 0, 0, WIDTH, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        PostMessageW(mini, glyph_msg, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static COLORREF pixel(int x, int y)
{
    HDC dc = GetDC(mini);
    COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(mini, dc);
    return c;
}

/* what control.dll does: move things about, paint at the old height, ask for the new one */
static LONG layout(int h)
{
    COLORREF before = pixel(100, 60);
    color = color == RGB(200, 0, 0) ? RGB(0, 0, 200) : RGB(200, 0, 0);
    height = h;
    if (!ui_panel_IsWindowVisible(panel)) wrong++;
    if (!ui_panel_IsWindowVisible(button)) wrong++;
    if (ui_panel_IsWindowVisible(hidden)) wrong++;
    MoveWindow(button, 10, h / 4, 50, 20, TRUE);
    RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    UpdateWindow(panel);
    if (ui_panel.held && pixel(100, 60) != before) wrong++;
    if (post_resize) PostMessageW(mini, resize_msg, 0, 0);
    return 7;
}
static LONG WINAPI add_callback(BYTE *b, void *e, void *d, HINSTANCE i, UINT id, const WCHAR *s,
                                int a, int c, int f, int g, int h, int k)
{
    CHECK(b == bar && e == (void *)1 && d == (void *)2 && i == (HINSTANCE)3 && id == 4 && s == (WCHAR *)5);
    CHECK(a == 6 && c == 7 && f == 8 && g == 9 && h == 10 && k == 11);
    return layout(NEW_H);
}
static LONG WINAPI add_window(BYTE *b, void *wnd, int w, int hh, HINSTANCE i, UINT id, const WCHAR *s,
                              int a, int c, int f, int g, int h, int k)
{
    CHECK(b == bar && wnd == (void *)1 && w == 2 && hh == 3 && i == (HINSTANCE)4 && id == 5 && s == (WCHAR *)6);
    CHECK(a == 7 && c == 8 && f == 9 && g == 10 && h == 11 && k == 12);
    return layout(NEW_H);
}
static LONG WINAPI remove_group(BYTE *b, int group, int redraw)
{
    CHECK(b == bar && group == 1 && redraw == 2);
    return layout(OLD_H);
}

/* like Solid Edge's loop, until there is nothing left */
static void loop(void)
{
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
    {
        MSG copy = m;
        DispatchMessageW(&m);
        ui_panel_end(&copy);
    }
    ui_panel_idle();
}

static BOOL shown_right(void)
{
    RECT rc;
    GetClientRect(panel, &rc);
    return (GetWindowLongPtrW(panel, GWL_STYLE) & WS_VISIBLE) && rc.bottom == height && pixel(100, 60) == color &&
           pixel(100, height - 2) == color && pixel(12, height / 4 + 2) == color;
}

static HWND window(const WCHAR *cls, HWND parent, DWORD style, int h)
{
    WNDCLASSW wc = { 0 };
    wc.lpfnWndProc = proc;
    wc.lpszClassName = cls;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    RegisterClassW(&wc);
    return CreateWindowExW(0, cls, L"", style, 0, 0, WIDTH, h, parent, NULL, NULL, NULL);
}

static void again(void) { loop(); paints = first_height = wrong = 0; }

int main(void)
{
    DWORD t0;
    MSG m;
    LONG n;

    resize_msg = RegisterWindowMessageW(L"ui_panel_test resize");
    glyph_msg = RegisterWindowMessageW(L"ui_panel_test glyphs");
    ui_panel.IsWindowVisible = IsWindowVisible;
    ui_panel.add_callback = add_callback;
    ui_panel.add_window = add_window;
    ui_panel.remove = remove_group;
    ui_echo.on = FALSE;
    ui_idle.tid = GetCurrentThreadId();
    height = OLD_H;
    color = RGB(200, 0, 0);
    mini = window(L"XTPDockingPaneMiniWnd", NULL, WS_POPUP | WS_CLIPCHILDREN, OLD_H);
    dialog = window(L"test dialog", mini, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, OLD_H);
    panel = window(L"XTPTaskPanel", dialog, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, OLD_H);
    button = window(L"test button", panel, WS_CHILD | WS_VISIBLE, 20);
    MoveWindow(button, 10, OLD_H / 4, 50, 20, FALSE);
    hidden = window(L"test button", panel, WS_CHILD, 20);
    *(HWND *)(bar + UI_PANEL_HWND) = panel;

    /* not on the screen yet: nothing to hold */
    ui_panel_hold(bar);
    CHECK(!ui_panel.held);
    ShowWindow(mini, SW_SHOWNA);
    loop();
    CHECK(shown_right());

    /* as it is without the change: painted at the old height first */
    ui_panel.on = FALSE;
    again();
    ui_panel_add_callback(bar, (void *)1, (void *)2, (HINSTANCE)3, 4, (WCHAR *)5, 6, 7, 8, 9, 10, 11);
    loop();
    printf("ui_panel: without it %d paints, the first at height %d of %d\n", paints, first_height, height);
    CHECK(paints >= 2 && first_height == OLD_H && shown_right());
    ui_panel_remove(bar, 1, 2);
    ui_panel.on = TRUE;

    again();
    CHECK(ui_panel_add_callback(bar, (void *)1, (void *)2, (HINSTANCE)3, 4, (WCHAR *)5, 6, 7, 8, 9, 10, 11) == 7);
    CHECK(ui_panel.held == panel && !paints && !wrong);
    loop();
    printf("ui_panel: with it %d paint(s), the first at height %d of %d\n", paints, first_height, height);
    CHECK(!ui_panel.held && !ui_panel.timer && paints == 1 && first_height == NEW_H && shown_right());

    again();
    CHECK(ui_panel_remove(bar, 1, 2) == 7);
    CHECK(!paints && !wrong);
    loop();
    CHECK(paints == 1 && first_height == OLD_H && shown_right());

    /* two changes in one go */
    again();
    n = ui_panel.holds;
    ui_panel_remove(bar, 1, 2);
    CHECK(ui_panel_add_window(bar, (void *)1, 2, 3, (HINSTANCE)4, 5, (WCHAR *)6, 7, 8, 9, 10, 11, 12) == 7);
    CHECK(ui_panel.holds == n + 1 && !wrong);
    loop();
    CHECK(paints == 1 && shown_right());

    /* the new height never comes: painted as soon as nothing is waiting */
    again();
    post_resize = 0;
    ui_panel_remove(bar, 1, 2);
    height = NEW_H;
    ui_panel_idle();
    CHECK(!ui_panel.held && paints == 1 && shown_right());

    /* and in a message loop that knows nothing of this, by the timer */
    again();
    ui_panel_remove(bar, 1, 2);
    height = NEW_H;
    t0 = GetTickCount();
    while (ui_panel.held && GetTickCount() - t0 < 3000)
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
    CHECK(!ui_panel.held && GetTickCount() - t0 < 1000 && shown_right());

    /* the panel is gone meanwhile */
    again();
    ui_panel_remove(bar, 1, 2);
    DestroyWindow(panel);
    loop();
    CHECK(!ui_panel.held && !ui_panel.timer);

    /* an object that is not laid out as expected */
    *(HWND *)(bar + UI_PANEL_HWND) = dialog;
    ui_panel_hold(bar);
    CHECK(!ui_panel.held);

    printf("ui_panel: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
