/* Stands in for Solid Edge to test ui_web.h: must be named Edge.exe and lie next to WebView2Loader.dll.
 *   Edge.exe <page> <ms until it asks for its browser> [<ms it stays open>]
 * Prints when the page was there. Has a browser folder of its own, not that of Solid Edge.
 * tests/run-ui-web-test.sh runs it. */
#include "../ui_web.h"

static LONGLONG freq, zero;
static double ms(void)
{
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return (n.QuadPart - zero) * 1000.0 / freq;
}

static const WCHAR *page;
static HWND win;
static void *view, *web;
static BOOL loaded, bad;
static double asked;
#define CALL(o, n, ...) ((HRESULT (STDMETHODCALLTYPE **)())*(void **)(o))[n]((o), ##__VA_ARGS__)

/* a callback for anything: Invoke(self, a, b) */
typedef struct { const void **vt; } cb;
static HRESULT STDMETHODCALLTYPE query(cb *c, REFIID iid, void **out) { *out = c; return S_OK; }
static ULONG STDMETHODCALLTYPE one(cb *c) { return 1; }

static HRESULT STDMETHODCALLTYPE page_done(cb *c, void *sender, void *args)
{
    printf("page loaded        %6.0f ms after asking\n", ms() - asked);
    loaded = TRUE;
    return S_OK;
}
static const void *page_vt[] = { query, one, one, page_done };
static cb page_cb = { page_vt };

static HRESULT STDMETHODCALLTYPE view_done(cb *c, HRESULT hr, void *v)
{
    RECT rc;
    LONGLONG token;
    UINT32 pid = 0;
    printf("view ready         %6.0f ms after asking, hr %08lx\n", ms() - asked, (unsigned long)hr);
    if (FAILED(hr)) { bad = TRUE; return S_OK; }
    view = v;
    CALL(view, 1);
    GetClientRect(win, &rc);
    CALL(view, 6, &rc);                 /* put_Bounds: a RECT is passed by reference */
    CALL(view, 25, &web);
    CALL(web, 37, &pid);
    CALL(web, 15, &page_cb, &token);
    CALL(web, 5, page);
    printf("browser process    %u\n", pid);
    return S_OK;
}
static const void *view_vt[] = { query, one, one, view_done };
static cb view_cb = { view_vt };

static HRESULT STDMETHODCALLTYPE env_done(cb *c, HRESULT hr, void *env)
{
    printf("environment ready  %6.0f ms after asking, hr %08lx\n", ms() - asked, (unsigned long)hr);
    if (FAILED(hr)) { bad = TRUE; return S_OK; }
    return CALL(env, 3, win, &view_cb);
}
static const void *env_vt[] = { query, one, one, env_done };
static cb env_cb = { env_vt };

/* the options that jengine.dll uses */
static HRESULT STDMETHODCALLTYPE opt_query(ui_web_options *o, REFIID iid, void **out) { return ui_web_opt_query(o, iid, out); }
static HRESULT STDMETHODCALLTYPE opt_language(ui_web_options *o, WCHAR **out)
{
    WCHAR l[LOCALE_NAME_MAX_LENGTH];
    GetUserDefaultLocaleName(l, LOCALE_NAME_MAX_LENGTH);
    return ui_web_copy(l, out);
}
static HRESULT STDMETHODCALLTYPE opt_version(ui_web_options *o, WCHAR **out) { return ui_web_copy(L"102.0.1245.22", out); }

static void pump(double until)
{
    MSG m;
    while (ms() < until && !bad)
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 5, QS_ALLINPUT);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
}

int main(void)
{
    static const __typeof__(*((ui_web_options *)0)->vt) vt =
        { opt_query, (void *)one, (void *)one, ui_web_opt_arguments, ui_web_opt_put, opt_language, ui_web_opt_put,
          opt_version, ui_web_opt_put, ui_web_opt_sign_on, ui_web_opt_put_sign_on };
    ui_web_options options = { (const void *)&vt };
    WNDCLASSW wc = { 0, DefWindowProcW, 0, 0, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"ui_web_test" };
    const char *e = getenv("MEMDC_GL_WEB_EARLY");
    WCHAR folder[MAX_PATH];
    LARGE_INTEGER q;
    HRESULT hr;
    int argc;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    QueryPerformanceFrequency(&q); freq = q.QuadPart;
    QueryPerformanceCounter(&q); zero = q.QuadPart;
    page = argv[1];
    GetTempPathW(MAX_PATH - 40, folder);
    wcscat(folder, L"ui_web_test");
    CreateDirectoryW(folder, NULL);
    SetEnvironmentVariableW(L"APPDATA", folder);
    ui_web_ole();
    ui_web.t0 = GetTickCount();
    ui_web.on = !(e && *e == '0');
    ui_web.log = TRUE;
    ui_web_start();
    ui_web.create = (void *)GetProcAddress(LoadLibraryW(L"WebView2Loader.dll"), "CreateCoreWebView2EnvironmentWithOptions");
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    RegisterClassW(&wc);
    win = CreateWindowW(wc.lpszClassName, L"start page", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 1500, 1100, NULL, NULL, wc.hInstance, NULL);
    pump(_wtoi(argv[2]));

    wcscat(folder, UI_WEB_FOLDER);
    asked = ms();
    hr = ui_web_create(NULL, folder, &options, (IUnknown *)&env_cb);
    if (FAILED(hr)) { printf("asking failed: %08lx\n", (unsigned long)hr); return 1; }
    pump(asked + (argc > 3 ? _wtoi(argv[3]) : 12000));
    if (view)
    {
        CALL(view, 24);
        CALL(view, 2);
    }
    pump(ms() + 300);
    printf("%s\n", loaded && !bad ? "ok" : "FAILED");
    return loaded && !bad ? 0 : 1;
}
