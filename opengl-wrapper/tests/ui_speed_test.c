/* Checks ui_speed.h: every answer from a registry snapshot and every menu message passed on by the hook replacement must
 * be what the plain Windows calls give. Then shows what the replacements save.
 * Run it with tests/run-ui-speed-test.sh. */
#define COBJMACROS
#include "../ui_speed.h"
#include <ole2.h>
#include <stdio.h>

static int checks, failures;
static double freq;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double now_us(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart * 1e6 / freq;
}

/* ---- registry ---- */
#define KEY L"Software\\memdc_gl ui_speed test"

/* Everything a reader can see through one handle, as text. real: ask the registry itself. */
static size_t describe(HKEY h, BOOL real, WCHAR *out, size_t max)
{
    size_t n = 0;
    DWORD i, n_sub, max_sub, max_cls, n_val, max_name, max_data;
    LSTATUS r;

    r = (real ? ui_reg.info : ui_RegQueryInfoKeyW)(h, NULL, NULL, NULL, &n_sub, &max_sub, &max_cls, &n_val, &max_name, &max_data, NULL, NULL);
    n += swprintf(out + n, max - n, L"info %ld %lu %lu %lu %lu %lu %lu\n", r, n_sub, max_sub, max_cls, n_val, max_name, max_data);
    for (i = 0; ; i++)
    {
        WCHAR name[300], cls[300];
        DWORD len = i == 2 ? 2 : 300, clen = 300;   /* one buffer that is too small */
        FILETIME ft = { 0 };
        r = (real ? ui_reg.enum_key : ui_RegEnumKeyExW)(h, i, name, &len, NULL, cls, &clen, &ft);
        n += swprintf(out + n, max - n, L"sub %lu: %ld %ls %ls %lx\n", i, r, r ? L"" : name, r ? L"" : cls, r ? 0 : ft.dwLowDateTime);
        if (r && r != ERROR_MORE_DATA) break;
    }
    for (i = 0; ; i++)
    {
        WCHAR name[300];
        BYTE data[600];
        DWORD len = i == 3 ? 1 : 300, type = 99, size = i == 4 ? 1 : 600, k;
        memset(data, 0xcc, sizeof(data));
        r = (real ? ui_reg.enum_value : ui_RegEnumValueW)(h, i, name, &len, NULL, &type, i & 1 ? data : NULL, &size);
        n += swprintf(out + n, max - n, L"val %lu: %ld %ls len %lu type %lu size %lu", i, r, r ? L"" : name, r ? 0 : len, r ? 0 : type, r ? 0 : size);
        for (k = 0; !r && k < 24; k++) n += swprintf(out + n, max - n, L" %02x", data[k]);
        n += swprintf(out + n, max - n, L"\n");
        if (r && r != ERROR_MORE_DATA) break;
    }
    {
        static const WCHAR *const names[] = { L"text", L"TEXT", L"number", L"unterminated", L"empty", L"", NULL, L"missing", L"multi", L"binary", L"odd" };
        static const DWORD sizes[] = { 600, 0, 4, 1 };
        DWORD s, k;
        for (i = 0; i < ARRAYSIZE(names); i++)
            for (s = 0; s < ARRAYSIZE(sizes); s++)
            {
                BYTE data[600];
                DWORD type = 99, size = sizes[s];
                memset(data, 0xcc, sizeof(data));
                r = (real ? ui_reg.query : ui_RegQueryValueExW)(h, names[i], NULL, &type, sizes[s] ? data : NULL, &size);
                n += swprintf(out + n, max - n, L"query %ls/%lu: %ld type %lu size %lu", names[i] ? names[i] : L"(null)", sizes[s], r, r && r != ERROR_MORE_DATA ? 0 : type, size);
                for (k = 0; !r && k < 24; k++) n += swprintf(out + n, max - n, L" %02x", data[k]);
                n += swprintf(out + n, max - n, L"\n");
            }
    }
    return n;
}

static void compare(const char *when)
{
    static WCHAR a[65536], b[65536];
    HKEY h = NULL, r = NULL;
    LSTATUS e1 = ui_RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &h);
    LSTATUS e2 = ui_reg.open(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &r);
    CHECK(e1 == e2, "%s: open %ld instead of %ld", when, e1, e2);
    if (!e1 && !e2)
    {
        describe(h, FALSE, a, ARRAYSIZE(a));
        describe(r, TRUE, b, ARRAYSIZE(b));
        if (wcscmp(a, b))
        {
            WCHAR *x = a, *y = b;
            while (*x == *y) { x++; y++; }
            while (x > a && x[-1] != '\n') { x--; y--; }
            CHECK(0, "%s: \"%.*ls\" instead of \"%.*ls\"", when, (int)wcscspn(x, L"\n"), x, (int)wcscspn(y, L"\n"), y);
        }
        else CHECK(1, "same");
    }
    if (!e1) CHECK(!ui_RegCloseKey(h), "%s: close", when);
    if (!e2) ui_reg.close(r);
}

static int cached(void)
{
    int i;
    for (i = 0; i < UI_REG_KEYS; i++)
        if (ui_reg.key[i] && !ui_reg.key[i]->dead && !_wcsicmp(ui_reg.key[i]->path, KEY)) return 1;
    return 0;
}

static void warm(void)
{
    int i;
    for (i = 0; i < 4; i++) compare("warming up");
}

/* what jengine's preference loader does for one lookup */
static void load_set(HKEY root, const WCHAR *path, BOOL real)
{
    HKEY h;
    DWORD i, n, len, type, size;
    WCHAR name[300];
    BYTE data[600];
    if ((real ? ui_reg.open : ui_RegOpenKeyExW)(root, path, 0, KEY_READ, &h)) return;
    (real ? ui_reg.info : ui_RegQueryInfoKeyW)(h, NULL, NULL, NULL, NULL, NULL, NULL, &n, NULL, NULL, NULL, NULL);
    for (i = 0; i < n; i++)
    {
        len = 300;
        if ((real ? ui_reg.enum_value : ui_RegEnumValueW)(h, i, name, &len, NULL, &type, NULL, NULL)) break;
        size = sizeof(data);
        (real ? ui_reg.query : ui_RegQueryValueExW)(h, name, NULL, &type, data, &size);
    }
    (real ? ui_reg.close : ui_RegCloseKey)(h);
}

static DWORD WINAPI hammer(void *arg)
{
    DWORD until = GetTickCount() + 700;
    while ((int)(GetTickCount() - until) < 0) load_set(HKEY_CURRENT_USER, KEY, FALSE);
    (void)arg;
    return 0;
}

static void test_registry(void)
{
    static const BYTE unterminated[] = { 'a', 0, 'b', 0 }, odd[] = { 'a', 0, 'b' }, bin[] = { 1, 2, 3, 4, 5 };
    HKEY k, sub, held, h2;
    DWORD v = 7, size, i;
    HANDLE t[3];
    double t0, t1, t2;
    WCHAR big[300];

    CHECK(ui_reg_patch(GetModuleHandleW(NULL)), "patching this program's own imports");
    RegDeleteTreeW(HKEY_CURRENT_USER, KEY);
    CHECK(!RegCreateKeyExW(HKEY_CURRENT_USER, KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL), "create");
    /* ui_reg.*: like a change made by another module, which the wrapper does not see */
    ui_reg.set_value(k, L"text", 0, REG_SZ, (const BYTE *)L"hello", 12);
    ui_reg.set_value(k, L"number", 0, REG_DWORD, (const BYTE *)&v, 4);
    ui_reg.set_value(k, L"unterminated", 0, REG_SZ, unterminated, sizeof(unterminated));
    ui_reg.set_value(k, L"odd", 0, REG_SZ, odd, sizeof(odd));
    ui_reg.set_value(k, L"empty", 0, REG_SZ, NULL, 0);
    ui_reg.set_value(k, L"multi", 0, REG_MULTI_SZ, (const BYTE *)L"one\0two\0", 18);
    ui_reg.set_value(k, L"binary", 0, REG_BINARY, bin, sizeof(bin));
    ui_reg.set_value(k, NULL, 0, REG_SZ, (const BYTE *)L"default", 16);
    RegCreateKeyExW(k, L"sub one", 0, (WCHAR *)L"some class", 0, KEY_ALL_ACCESS, NULL, &sub, NULL);
    ui_reg.close(sub);
    RegCreateKeyExW(k, L"sub two", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sub, NULL);
    ui_reg.close(sub);
    RegCreateKeyExW(k, L"sub three", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sub, NULL);
    ui_reg.close(sub);

    warm();
    CHECK(cached(), "a key opened four times is answered from memory");
    i = ui_reg.hits;
    compare("from memory");
    CHECK(ui_reg.hits == (LONG)i + 1, "the comparison used the snapshot");

    /* a change by somebody else must be visible to the very next reader */
    for (v = 100; v < 160; v++)
    {
        DWORD got = 0;
        ui_reg.set_value(k, L"number", 0, REG_DWORD, (const BYTE *)&v, 4);
        size = 4;
        if (!ui_RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &held))
        {
            ui_RegQueryValueExW(held, L"number", NULL, NULL, (BYTE *)&got, &size);
            ui_RegCloseKey(held);
        }
        CHECK(got == v, "changed value %lu, read %lu", v, got);
    }
    warm();
    ui_reg.set_value(k, L"new value", 0, REG_SZ, (const BYTE *)L"x", 4);
    compare("value added");
    warm();
    ui_reg.del_value(k, L"new value");
    compare("value deleted");
    warm();
    RegCreateKeyExW(k, L"sub four", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sub, NULL);
    ui_reg.close(sub);
    compare("subkey added");
    warm();
    ui_reg.del_key(k, L"sub four");
    compare("subkey deleted");

    /* a change by the program itself, through the redirected function */
    warm();
    v = 4711;
    ui_RegSetValueExW(k, L"number", 0, REG_DWORD, (const BYTE *)&v, 4);
    CHECK(!cached(), "own change drops the snapshot");
    compare("own change");

    /* a handle that stays open across a change, and one that is closed after the snapshot is gone */
    warm();
    CHECK(!ui_RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &held), "open");
    CHECK(!ui_RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &h2), "open twice");
    v = 4712;
    ui_reg.set_value(k, L"number", 0, REG_DWORD, (const BYTE *)&v, 4);
    Sleep(30);
    i = 0; size = 4;
    ui_RegQueryValueExW(held, L"number", NULL, NULL, (BYTE *)&i, &size);
    CHECK(i == 4712, "open handle sees the change (%lu)", i);
    CHECK(!ui_RegCloseKey(held), "close first");
    i = 0; size = 4;
    CHECK(!ui_RegQueryValueExW(h2, L"number", NULL, NULL, (BYTE *)&i, &size) && i == 4712, "second handle still works");
    CHECK(!ui_RegCloseKey(h2), "close second");
    CHECK(ui_RegQueryValueExW(h2, L"number", NULL, NULL, (BYTE *)&i, &size) != 0, "really closed");

    /* a key that is deleted and created again */
    warm();
    ui_reg.close(k);
    RegDeleteTreeW(HKEY_CURRENT_USER, KEY);
    compare("key deleted");
    RegCreateKeyExW(HKEY_CURRENT_USER, KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL);
    v = 1;
    ui_reg.set_value(k, L"number", 0, REG_DWORD, (const BYTE *)&v, 4);
    compare("key created again");
    warm();

    /* readers in three threads while the values change */
    for (i = 0; i < 3; i++) t[i] = CreateThread(NULL, 0, hammer, NULL, 0, NULL);
    for (i = 0; i < 60; i++) { ui_reg.set_value(k, L"number", 0, REG_DWORD, (const BYTE *)&i, 4); Sleep(i & 7); }
    WaitForMultipleObjects(3, t, TRUE, INFINITE);
    compare("after three threads");

    /* what one lookup of a preference that was never stored costs */
    for (i = 0; i < 40; i++)
    {
        swprintf(big, ARRAYSIZE(big), L"Preference number %lu", i);
        ui_reg.set_value(k, big, 0, REG_DWORD, (const BYTE *)&i, 4);
    }
    warm();
    t0 = now_us();
    for (i = 0; i < 200; i++) load_set(HKEY_CURRENT_USER, KEY, TRUE);
    t1 = now_us();
    for (i = 0; i < 200; i++) load_set(HKEY_CURRENT_USER, KEY, FALSE);
    t2 = now_us();
    printf("one lookup in a set of 41 preferences: %.0f us, from memory %.1f us\n", (t1 - t0) / 200, (t2 - t1) / 200);
    ui_reg.close(k);
    RegDeleteTreeW(HKEY_CURRENT_USER, KEY);
}

/* ---- OLE menu hooks ---- */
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
        DestroyWindow(CreateWindowExW(0, L"ui_speed_test", L"", WS_CHILD | WS_VISIBLE, 5, 5, 20, 20, frame, NULL, NULL, NULL));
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
    wc.lpszClassName = L"ui_speed_test";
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
    test_registry();
    test_ole_menu();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
