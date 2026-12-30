/* Checks the two parts of dwrite.dll that change calls to Windows: font names and the smallest size during a drag.
 * Also whether a window that the program makes taller stays on the screen.
 * It is built twice: with -DFAKE_QT as a library called qwindows.dll, the name of the Qt library that dwrite.dll looks
 * for, and as the test program, which makes its window and reads its fonts through that library.
 *   window_test.exe      exit code 0 when all checks pass
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#ifdef FAKE_QT

__declspec(dllexport) HWND make_window(const WCHAR *class_name)
{
    return CreateWindowExW(0, class_name, L"window_test", WS_OVERLAPPEDWINDOW, 100, 100, 700, 600, NULL, NULL, NULL, NULL);
}

__declspec(dllexport) BOOL get_metrics(NONCLIENTMETRICSW *metrics)
{
    metrics->cbSize = sizeof(*metrics);
    return SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(*metrics), metrics, 0);
}

#else

static int min_width, min_height, failed;

static int own_height, syncs, sizes;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_GETMINMAXINFO && min_height) {
        ((MINMAXINFO *)lparam)->ptMinTrackSize.x = min_width;
        ((MINMAXINFO *)lparam)->ptMinTrackSize.y = min_height;
        return 0;
    }
    if (message == WM_SIZE) sizes++;
    /* like KeyShot: the program picks its own height for every new size */
    if (message == WM_WINDOWPOSCHANGING && own_height && !(((WINDOWPOS *)lparam)->flags & SWP_NOSIZE))
        ((WINDOWPOS *)lparam)->cy = own_height;
    if (message == WM_WINDOWPOSCHANGED && (((WINDOWPOS *)lparam)->flags & SWP_FRAMECHANGED)) syncs++;
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while (GetTickCount() < end) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(5);
    }
}

static void check(const char *what, BOOL ok)
{
    printf("  %-58s %s\n", what, ok ? "ok" : "WRONG");
    if (!ok) failed = 1;
}

/* One step of a drag to 500 x 300, as Wine reports it. */
static RECT drag(HWND hwnd, WPARAM edge)
{
    RECT rect = { 200, 200, 700, 500 };
    SendMessageW(hwnd, WM_SIZING, edge, (LPARAM)&rect);
    return rect;
}

/* How far the bottom of the window is below the usable part of the screen, after the program made it 400 taller there. */
static int below_after_growing(HWND hwnd, const RECT *work, BOOL by_hand)
{
    RECT r = { 0, 0, 0, 0 };

    SetWindowPos(hwnd, NULL, 100, work->bottom - 600, 700, 500, SWP_NOZORDER | SWP_NOACTIVATE);
    pump(500);
    if (by_hand) drag(hwnd, WMSZ_BOTTOM);
    SetWindowPos(hwnd, NULL, 0, 0, 700, 900, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(500);
    GetClientRect(hwnd, &r);
    MapWindowPoints(hwnd, NULL, (POINT *)&r, 2);
    return r.bottom - work->bottom;
}

static BOOL is(RECT r, int left, int top, int right, int bottom)
{
    return r.left == left && r.top == top && r.right == right && r.bottom == bottom;
}

int main(void)
{
    HWND (*make_window)(const WCHAR *);
    BOOL (*get_metrics)(NONCLIENTMETRICSW *);
    WNDCLASSW class = { .lpfnWndProc = window_proc, .lpszClassName = L"window_test" };
    WCHAR locale[LOCALE_NAME_MAX_LENGTH] = L"";
    NONCLIENTMETRICSW metrics;
    MONITORINFO monitor = { .cbSize = sizeof(monitor) };
    LOGFONTW wanted;
    DWORD size = sizeof(wanted);
    HMODULE qt;
    HWND hwnd;
    RECT r;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LoadLibraryW(L"dwrite.dll"); /* as in KeyShot: before qwindows.dll */
    if (!(qt = LoadLibraryW(L"qwindows.dll"))) return 2;
    make_window = (void *)GetProcAddress(qt, "make_window");
    get_metrics = (void *)GetProcAddress(qt, "get_metrics");
    class.hInstance = GetModuleHandleW(NULL);
    if (!RegisterClassW(&class) || !(hwnd = make_window(L"window_test")) || !get_metrics(&metrics)) return 2;

    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"MessageFont", RRF_RT_REG_BINARY, NULL, &wanted, &size))
        printf("  no MessageFont in the registry: font name not checked\n");
    else {
        printf("  %ls: font '%ls', registry '%ls'\n", locale, metrics.lfMessageFont.lfFaceName, wanted.lfFaceName);
        check("font name is the one in the registry", !lstrcmpiW(metrics.lfMessageFont.lfFaceName, wanted.lfFaceName));
    }

    check("window without a minimum follows the drag", is(drag(hwnd, WMSZ_BOTTOMRIGHT), 200, 200, 700, 500));
    min_width = 600; min_height = 400; /* the program raises its minimum during the drag */
    r = drag(hwnd, WMSZ_BOTTOMRIGHT);
    check("minimum, bottom right: top left stays", r.left == 200 && r.top == 200 && r.right >= 800 && r.right <= 801
        && r.bottom >= 600 && r.bottom <= 601);
    r = drag(hwnd, WMSZ_TOPLEFT);
    check("minimum, top left: bottom right stays", r.right == 700 && r.bottom == 500 && r.left <= 100 && r.left >= 99
        && r.top <= 100 && r.top >= 99);
    min_width = min_height = 20000;
    r = drag(hwnd, WMSZ_BOTTOMRIGHT);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    check("minimum larger than the screen: held to the screen", r.right - r.left <= monitor.rcWork.right - monitor.rcWork.left + 40
        && r.bottom - r.top > 400 && r.bottom - r.top <= monitor.rcWork.bottom - monitor.rcWork.top);
    min_width = min_height = 0;
    check("minimum gone: follows the drag again", is(drag(hwnd, WMSZ_BOTTOMRIGHT), 200, 200, 700, 500));
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    pump(400);
    SetWindowPos(hwnd, NULL, 0, 0, 700, 20000, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(hwnd, &r);
    check("program asks for more than the screen: gets the screen", r.bottom - r.top > 400
        && r.bottom - r.top <= monitor.rcWork.bottom - monitor.rcWork.top);
    pump(400);
    sizes = 0;
    SetWindowPos(hwnd, NULL, 0, 0, 700, 20000, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(400);
    GetWindowRect(hwnd, &r);
    check("asks again and nothing changes: is told its size", sizes == 2 && r.bottom - r.top > 400);
    own_height = 500;
    syncs = 0;
    SetWindowPos(hwnd, NULL, 0, 0, 800, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(1000);
    GetWindowRect(hwnd, &r);
    check("after a new size, Wine sets the Mac window once more", r.bottom - r.top == 500 && syncs == 1);
    own_height = 0;
    check("program makes it taller: bottom stays on the screen", below_after_growing(hwnd, &monitor.rcWork, FALSE) <= 0);
    min_width = 600; min_height = 900;
    SetWindowPos(hwnd, NULL, 100, monitor.rcWork.bottom - 600, 700, 500, SWP_NOZORDER | SWP_NOACTIVATE);
    pump(500);
    GetClientRect(hwnd, &r);
    MapWindowPoints(hwnd, NULL, (POINT *)&r, 2);
    check("kept at its minimum height: bottom stays on the screen", r.bottom <= monitor.rcWork.bottom);
    min_width = min_height = 0;
    check("made taller by hand: stays where it is", below_after_growing(hwnd, &monitor.rcWork, TRUE) > 200);
    check("window closes", DestroyWindow(hwnd) && !IsWindow(hwnd));
    return failed;
}

#endif
