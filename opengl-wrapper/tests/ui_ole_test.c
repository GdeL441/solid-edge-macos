/* Checks ui_ole.h: every menu message has to end up where ole32's own hooks send it. Then shows what the hooks cost. */
#define COBJMACROS
#include "../ui_ole.h"
#include <ole2.h>
#include <wchar.h>

static int checks, failures;
static double freq;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double now_us(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart * 1e6 / freq;
}

static HWND frame, object, other;
static HMENU menu, sub_menu[6], stray;
static WCHAR trace[65536];

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITMENU || msg == WM_INITMENUPOPUP || msg == WM_MENUSELECT || msg == WM_DRAWITEM || msg == WM_COMMAND)
    {
        size_t n = wcslen(trace);
        swprintf(trace + n, ARRAYSIZE(trace) - n, L"%ls %x %llx %llx\n", hwnd == frame ? L"frame" : hwnd == object ? L"object" : L"other",
                 msg, (unsigned long long)wp, msg == WM_DRAWITEM ? 0ull : (unsigned long long)lp);
        return 0;
    }
    if (msg == WM_USER + 5) return 7;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void pump(void)
{
    MSG msg, copy;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(ui_ole_dispatch(&msg, &copy));
}

/* Every kind of menu traffic, to the frame and to another window. The trace shows who got what. */
static void menu_traffic(void)
{
    DRAWITEMSTRUCT item = { ODT_MENU }, button = { ODT_BUTTON };
    HWND to[2];
    int i, k;
    to[0] = frame;
    to[1] = other;
    trace[0] = 0;
    for (k = 0; k < 2; k++)
        for (i = -2; i < 6; i++)
        {
            HMENU m = i == -2 ? menu : i == -1 ? stray : sub_menu[i];
            SendMessageW(to[k], WM_INITMENU, (WPARAM)menu, 0);
            SendMessageW(to[k], WM_INITMENUPOPUP, (WPARAM)m, i);
            SendMessageW(to[k], WM_DRAWITEM, 0, (LPARAM)&item);
            SendMessageW(to[k], WM_DRAWITEM, 5, (LPARAM)&button);
            PostMessageW(to[k], WM_COMMAND, 100 + i, 0);
            PostMessageW(to[k], WM_COMMAND, MAKEWPARAM(100 + i, 1), 0);
            pump();
            SendMessageW(to[k], WM_MENUSELECT, MAKEWPARAM(100 + i, MF_POPUP), (LPARAM)m);
            SendMessageW(to[k], WM_MENUSELECT, MAKEWPARAM(100 + i, 0), (LPARAM)m);
            SendMessageW(to[k], WM_MENUSELECT, MAKEWPARAM(100 + i, MF_SYSMENU | MF_POPUP), (LPARAM)m);
            SendMessageW(to[k], WM_COMMAND, 200 + i, 0);
            PostMessageW(to[k], WM_COMMAND, 300 + i, 0);
            pump();
        }
}

static double send_cost(void)
{
    double t = now_us();
    int i;
    for (i = 0; i < 2000; i++) if (SendMessageW(other, WM_USER + 5, 0, 0) != 7) return -1;
    return (now_us() - t) / 2000;
}

static double window_cost(void)
{
    double t = now_us();
    int i;
    for (i = 0; i < 100; i++)
        DestroyWindow(CreateWindowExW(0, L"ui_ole_test", L"", WS_CHILD | WS_VISIBLE, 5, 5, 20, 20, frame, NULL, NULL, NULL));
    return (now_us() - t) / 100;
}

static void test_ole_menu(void)
{
    static WCHAR plain[65536], real[65536];
    WNDCLASSW wc = { 0 };
    OLEMENUGROUPWIDTHS widths = { { 1, 1, 1, 1, 1, 1 } };
    HOLEMENU desc;
    double none_send, none_wnd, real_send, real_wnd, own_send, own_wnd;
    int i, round;

    CHECK(SUCCEEDED(OleInitialize(NULL)), "OleInitialize");
    wc.lpfnWndProc = wnd_proc;
    wc.lpszClassName = L"ui_ole_test";
    RegisterClassW(&wc);
    menu = CreateMenu();
    stray = CreatePopupMenu();
    for (i = 0; i < 6; i++)
    {
        sub_menu[i] = CreatePopupMenu();
        AppendMenuW(sub_menu[i], MF_STRING, 10 + i, L"item");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub_menu[i], L"popup");
    }
    frame = CreateWindowExW(0, wc.lpszClassName, L"frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 500, 400, NULL, NULL, NULL, NULL);
    object = CreateWindowExW(0, wc.lpszClassName, L"object", WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, frame, NULL, NULL, NULL);
    other = CreateWindowExW(0, wc.lpszClassName, L"other", WS_CHILD | WS_VISIBLE, 100, 0, 100, 100, frame, NULL, NULL, NULL);
    pump();
    menu_traffic();
    wcscpy(plain, trace);
    none_send = send_cost();
    none_wnd = window_cost();

    desc = OleCreateMenuDescriptor(menu, &widths);
    CHECK(OleSetMenuDescriptor(desc, frame, object, NULL, NULL) == S_OK, "install, real hooks");
    menu_traffic();
    wcscpy(real, trace);
    CHECK(wcscmp(plain, real), "the hooks change something at all");
    real_send = send_cost();
    real_wnd = window_cost();
    CHECK(OleSetMenuDescriptor(NULL, frame, NULL, NULL, NULL) == S_OK, "remove, real hooks");
    menu_traffic();
    CHECK(!wcscmp(plain, trace), "real hooks are gone");

    for (round = 0; round < 3; round++)
    {
        ui_ole_begin(frame);
        CHECK(OleSetMenuDescriptor(desc, frame, object, NULL, NULL) == S_OK, "install, round %d", round);
        ui_ole_end();
        CHECK(ui_ole.callwnd && ui_ole.getmsg && ui_ole.frame == frame, "handled here, round %d", round);
        CHECK(ui_ole.installs == round + 1, "counted, round %d", round);
        menu_traffic();
        if (wcscmp(real, trace))
        {
            WCHAR *x = trace, *y = real;
            while (*x == *y) { x++; y++; }
            while (x > trace && x[-1] != '\n') { x--; y--; }
            CHECK(0, "round %d: \"%.*ls\" instead of \"%.*ls\"", round, (int)wcscspn(x, L"\n"), x, (int)wcscspn(y, L"\n"), y);
        }
        else CHECK(1, "same");
        own_send = send_cost();
        own_wnd = window_cost();
        ui_ole_begin(frame);
        CHECK(OleSetMenuDescriptor(desc, frame, object, NULL, NULL) == E_FAIL, "a second install fails as before");
        ui_ole_end();
        CHECK(OleSetMenuDescriptor(NULL, frame, NULL, NULL, NULL) == S_OK, "remove, round %d", round);
        CHECK(!ui_ole.callwnd && !ui_ole.getmsg, "nothing left, round %d", round);
        CHECK(OleSetMenuDescriptor(NULL, frame, NULL, NULL, NULL) == E_FAIL, "a second removal fails as before");
        menu_traffic();
        CHECK(!wcscmp(plain, trace), "back to normal, round %d", round);
    }
    {
        /* other hooks still go to Wine */
        HHOOK hk = SetWindowsHookExW(WH_CBT, (HOOKPROC)GetProcAddress(GetModuleHandleW(L"user32.dll"), "DefWindowProcW"), NULL, GetCurrentThreadId());
        CHECK(hk && hk != UI_OLE_CALLWND && UnhookWindowsHookEx(hk), "a real hook");
    }
    DestroyWindow(frame);
    CHECK(!ui_ole.sub[0].hwnd, "frame forgotten");
    printf("one SendMessage: %.2f us, with ole32's hooks %.1f us, with the replacement %.2f us\n", none_send, real_send, own_send);
    printf("create and destroy a child window: %.0f us, with ole32's hooks %.0f us, with the replacement %.0f us\n", none_wnd, real_wnd, own_wnd);
    CHECK(own_send < real_send / 5, "the replacement is faster");
}

int main(void)
{
    LARGE_INTEGER q;
    QueryPerformanceFrequency(&q);
    freq = (double)q.QuadPart;
    test_ole_menu();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
