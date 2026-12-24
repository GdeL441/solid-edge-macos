/* Tests ui_echo.h: what was painted is flushed once more when it is quiet, and nothing on the window changes. That macOS
 * then shows it can only be seen on a Mac. */
#include "../ui_echo.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rc;
        HBRUSH b = CreateSolidBrush(RGB(10, 200, 30));
        BeginPaint(h, &ps);
        GetClientRect(h, &rc);
        FillRect(ps.hdc, &rc, b);
        DeleteObject(b);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void pump(DWORD ms)
{
    DWORD t0 = GetTickCount();
    MSG m;
    while (GetTickCount() - t0 < ms)
    {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(1);
    }
}

int main(void)
{
    WNDCLASSW wc = { 0, proc, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"ui_echo_test" };
    HWND a, child, gone;
    HDC dc;
    LONG n;
    int i;

    RegisterClassW(&wc);
    a = CreateWindowW(wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 50, 50, 200, 100, NULL, NULL, wc.hInstance, NULL);
    child = CreateWindowW(wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 20, 20, 60, 20, a, NULL, wc.hInstance, NULL);
    pump(100);

    ui_echo_painted(WM_MOUSEMOVE, a, a);
    CHECK(!ui_echo.ready);                          /* no thread before it is needed */
    ui_echo_painted(WM_PAINT, child, a);
    CHECK(ui_echo.ready && ui_echo.echoes == 0);
    pump(150);
    CHECK(ui_echo.echoes == 1);                     /* one paint, one echo */
    dc = GetDC(child);
    CHECK(GetPixel(dc, 0, 0) == RGB(10, 200, 30));
    ReleaseDC(child, dc);

    for (i = 0; i < 5; i++) { ui_echo_painted(WM_CHAR, child, a); Sleep(2); }
    pump(150);
    CHECK(ui_echo.echoes == 2);                     /* a burst makes one */

    n = ui_echo.echoes;
    for (i = 0; i < 60; i++) { ui_echo_painted(WM_PAINT, a, a); Sleep(5); }
    CHECK(ui_echo.echoes - n >= 2);                 /* painting without a pause still shows */
    pump(150);

    n = ui_echo.echoes;
    gone = CreateWindowW(wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 300, 50, 50, 50, NULL, NULL, wc.hInstance, NULL);
    ui_echo_painted(WM_PAINT, gone, gone);
    DestroyWindow(gone);
    pump(150);
    CHECK(ui_echo.echoes == n);                     /* a window that is gone is left alone */
    DestroyWindow(child);
    ui_echo_painted(WM_KEYDOWN, child, a);          /* Enter closed the box: the window below it counts */
    pump(150);
    CHECK(ui_echo.echoes == n + 1);
    ShowWindow(a, SW_HIDE);
    ui_echo_painted(WM_PAINT, a, a);
    pump(150);
    CHECK(ui_echo.echoes == n + 1);

    ui_echo.on = FALSE;
    ui_echo_painted(WM_PAINT, a, a);
    CHECK(ui_echo.n == 0);
    printf("ui_echo_test: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
