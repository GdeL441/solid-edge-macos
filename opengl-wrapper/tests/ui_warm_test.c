/* Tests ui_warm.h and measures what it is for: how long the first tooltip page takes after the message loop had a rest.
 *   ui_warm_test.exe <page.html> warm|cold
 * This program stands in for jengine.dll's message loop. No window is shown. */
#include "../ui_warm.h"

static int failed, checks, others;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static void other(void) { others++; }
static double worst;

static double ms(LONGLONG t) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)t * 1000.0 / (double)f.QuadPart; }

static void step(void)
{
    MSG m;
    LONGLONG t0;
    double took;
    if (!ui_idle_GetMessageW(&m, NULL, 0, 0)) exit(1);
    t0 = ui_idle_now();
    TranslateMessage(&m);
    DispatchMessageW(&m);
    if ((took = ms(ui_idle_now() - t0)) > worst) worst = took;
}

static BOOL CALLBACK count_visible(HWND hwnd, LPARAM n) { if (IsWindowVisible(hwnd)) ++*(int *)n; return TRUE; }

int main(int argc, char **argv)
{
    WCHAR page[MAX_PATH];
    BOOL warm = argc < 3 || strcmp(argv[2], "cold");
    LONGLONG t0;
    DWORD end;
    READYSTATE ready;
    HWND keys;
    int visible = 0, seen = 0;

    if (argc < 2 || !MultiByteToWideChar(CP_ACP, 0, argv[1], -1, page, MAX_PATH)) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    OleInitialize(NULL);
    ui_idle.GetMessageW = GetMessageW;
    ui_idle.PeekMessageW = PeekMessageW;
    ui_idle.tid = GetCurrentThreadId();
    ui_idle_waiting = other;
    ui_warm.on = warm;
    ui_warm.page = page;
    ui_warm.log = TRUE;
    ui_warm_init();

    keys = CreateWindowW(L"Static", NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    SetFocus(keys);
    SetTimer(NULL, 0, 100, NULL);          /* keeps the loop going */
    end = GetTickCount() + 9000;
    while ((int)(end - GetTickCount()) > 0)
    {
        step();
        seen |= 1 << ui_warm.state;
        EnumThreadWindows(ui_idle.tid, count_visible, (LPARAM)&visible);
    }
    CHECK(others > 10);
    CHECK(!visible);
    CHECK(GetFocus() == keys);             /* what is typed still goes where it went */
    if (warm)
    {
        CHECK(seen == ((1 << UI_WARM_WAIT) | (1 << UI_WARM_LOADING) | (1 << UI_WARM_LOADED) | (1 << UI_WARM_DONE)));
        CHECK(!ui_warm.web && !ui_warm.hwnd);
    }
    else CHECK(ui_warm.state == UI_WARM_NEW && !GetModuleHandleW(L"xul.dll"));

    /* the first tooltip */
    ui_warm.on = FALSE;
    worst = 0;
    t0 = ui_idle_now();
    CHECK(ui_warm_load());
    while (ui_warm.web && SUCCEEDED(IWebBrowser2_get_ReadyState(ui_warm.web, &ready)) && ready != READYSTATE_COMPLETE &&
           ms(ui_idle_now() - t0) < 20000) step();
    CHECK(ready == READYSTATE_COMPLETE);
    printf("first tooltip page, %s: %.0f ms, longest message %.0f ms\n", warm ? "after the rest" : "as before",
           ms(ui_idle_now() - t0), worst);
    ui_warm_close();

    /* a page that is not there: no control, and no second try */
    ui_warm.on = TRUE;
    ui_warm.page = NULL;
    ui_warm.state = UI_WARM_WAIT;
    ui_warm.since = GetTickCount() - UI_WARM_AFTER_MS;
    end = GetTickCount() + 3000;
    while (ui_warm.state != UI_WARM_DONE && (int)(end - GetTickCount()) > 0) step();
    CHECK(ui_warm.state == UI_WARM_DONE && !ui_warm.web && !ui_warm.hwnd);

    printf("ui_warm: %d of %d checks passed\n", checks - failed, checks);
    return failed != 0;
}
