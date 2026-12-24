/* Starts the browser of the start page early (docs/ui-idle.md). Included by memdc_gl.c and tests/ui_web_test.c.
 *
 * Solid Edge shows its start page, a file on disk, in Edge WebView2. jengine.dll asks for that browser when its window is
 * nearly done, and then waits for msedgewebview2.exe and its helpers to start. A second user of the same browser folder in
 * the same process shares the browser that is already running. So a thread of the wrapper asks for it while Solid Edge is
 * still loading, keeps it running with a hidden view, and lets go of it once jengine.dll has its own.
 *
 * Sharing only works with the same folder and the same options, so these are the ones jengine.dll uses: the folder of its
 * settings and the language of the user. With another folder the early browser would be of no use, but do no harm. */
#ifndef UI_WEB_H
#define UI_WEB_H

#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_WEB_FOLDER L"\\Siemens\\Solid Edge\\Version 226"     /* in %APPDATA% */
#define UI_WEB_VERSION L"102.0.1245.22"     /* the oldest WebView2 that jengine.dll accepts */
#define UI_WEB_RELEASE_MS 5000      /* after jengine.dll asked for its browser */
#define UI_WEB_GIVE_UP_MS 60000     /* it never did: Solid Edge was started with a document, for example */

/* The parts of WebView2.h that are needed here. Methods that are not called are only counted. */
typedef struct ui_web_env ui_web_env;
typedef struct ui_web_view ui_web_view;
struct ui_web_env
{
    const struct
    {
        void *QueryInterface;
        ULONG (STDMETHODCALLTYPE *AddRef)(ui_web_env *);
        ULONG (STDMETHODCALLTYPE *Release)(ui_web_env *);
        HRESULT (STDMETHODCALLTYPE *CreateController)(ui_web_env *, HWND, void *);
    } *vt;
};
struct ui_web_view
{
    const struct
    {
        void *QueryInterface;
        ULONG (STDMETHODCALLTYPE *AddRef)(ui_web_view *);
        ULONG (STDMETHODCALLTYPE *Release)(ui_web_view *);
        void *get_IsVisible;
        HRESULT (STDMETHODCALLTYPE *put_IsVisible)(ui_web_view *, BOOL);
        void *unused[19];
        HRESULT (STDMETHODCALLTYPE *Close)(ui_web_view *);
    } *vt;
};
typedef struct ui_web_options ui_web_options;
struct ui_web_options
{
    const struct
    {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(ui_web_options *, REFIID, void **);
        ULONG (STDMETHODCALLTYPE *AddRef)(ui_web_options *);
        ULONG (STDMETHODCALLTYPE *Release)(ui_web_options *);
        HRESULT (STDMETHODCALLTYPE *get_Arguments)(ui_web_options *, WCHAR **);
        HRESULT (STDMETHODCALLTYPE *put_Arguments)(ui_web_options *, const WCHAR *);
        HRESULT (STDMETHODCALLTYPE *get_Language)(ui_web_options *, WCHAR **);
        HRESULT (STDMETHODCALLTYPE *put_Language)(ui_web_options *, const WCHAR *);
        HRESULT (STDMETHODCALLTYPE *get_Version)(ui_web_options *, WCHAR **);
        HRESULT (STDMETHODCALLTYPE *put_Version)(ui_web_options *, const WCHAR *);
        HRESULT (STDMETHODCALLTYPE *get_SignOn)(ui_web_options *, BOOL *);
        HRESULT (STDMETHODCALLTYPE *put_SignOn)(ui_web_options *, BOOL);
    } *vt;
};
typedef HRESULT (STDAPICALLTYPE *ui_web_create_fn)(const WCHAR *, const WCHAR *, ui_web_options *, IUnknown *);

static const GUID ui_web_iid_unknown = { 0, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID ui_web_iid_options = { 0x2fde08a8, 0x1e9a, 0x4766, { 0x8c, 0x05, 0x95, 0xa9, 0xce, 0xb9, 0xd1, 0xc5 } };
static const GUID ui_web_iid_env_done = { 0x4e8a3389, 0xc9d8, 0x4bd2, { 0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d } };
static const GUID ui_web_iid_view_done = { 0x6c4819f3, 0xc9b7, 0x4260, { 0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c } };

static struct
{
    BOOL on, log;
    ui_web_create_fn create;                    /* what jengine.dll imported */
    /* ole32.dll, which the wrapper is not linked to */
    HRESULT (WINAPI *init)(void *, DWORD);
    void (WINAPI *uninit)(void);
    void *(WINAPI *alloc)(SIZE_T);
    void (WINAPI *free)(void *);
    HANDLE asked;                               /* set once jengine.dll asks for its browser */
    LONG started, told;
    DWORD t0;
    WCHAR folder[MAX_PATH], language[LOCALE_NAME_MAX_LENGTH];
    /* only used by the thread */
    BOOL failed;
    HWND parent;                                /* never shown; as a child of HWND_MESSAGE the view would be on screen */
    ui_web_env *env;
    ui_web_view *view;
} ui_web = { TRUE };

static BOOL ui_web_ole(void)
{
    HMODULE ole = LoadLibraryW(L"ole32.dll");   /* loaded by Solid Edge anyway */
    if (!ole) return FALSE;
    ui_web.init = (void *)GetProcAddress(ole, "CoInitializeEx");
    ui_web.uninit = (void *)GetProcAddress(ole, "CoUninitialize");
    ui_web.alloc = (void *)GetProcAddress(ole, "CoTaskMemAlloc");
    ui_web.free = (void *)GetProcAddress(ole, "CoTaskMemFree");
    return ui_web.init && ui_web.uninit && ui_web.alloc && ui_web.free;
}

/* The options of the early browser. All objects here are static, so counting references is not needed. */
static ULONG STDMETHODCALLTYPE ui_web_one(void *self) { return 1; }

static HRESULT STDMETHODCALLTYPE ui_web_opt_query(ui_web_options *self, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &ui_web_iid_unknown) || IsEqualGUID(iid, &ui_web_iid_options) ? self : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT ui_web_copy(const WCHAR *s, WCHAR **out)
{
    size_t size = (wcslen(s) + 1) * sizeof(*s);
    if (!*s) { *out = NULL; return S_OK; }
    if (!(*out = ui_web.alloc(size))) return E_OUTOFMEMORY;
    memcpy(*out, s, size);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ui_web_opt_arguments(ui_web_options *self, WCHAR **out) { return ui_web_copy(L"", out); }
static HRESULT STDMETHODCALLTYPE ui_web_opt_language(ui_web_options *self, WCHAR **out)
{
    return ui_web_copy(ui_web.language, out);
}
static HRESULT STDMETHODCALLTYPE ui_web_opt_version(ui_web_options *self, WCHAR **out)
{
    return ui_web_copy(UI_WEB_VERSION, out);
}
static HRESULT STDMETHODCALLTYPE ui_web_opt_sign_on(ui_web_options *self, BOOL *out) { *out = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE ui_web_opt_put(ui_web_options *self, const WCHAR *s) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ui_web_opt_put_sign_on(ui_web_options *self, BOOL b) { return E_NOTIMPL; }

/* The two "it is ready" callbacks, called on the thread below. */
typedef struct ui_web_done ui_web_done;
struct ui_web_done
{
    const struct
    {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(ui_web_done *, REFIID, void **);
        ULONG (STDMETHODCALLTYPE *AddRef)(ui_web_done *);
        ULONG (STDMETHODCALLTYPE *Release)(ui_web_done *);
        HRESULT (STDMETHODCALLTYPE *Invoke)(ui_web_done *, HRESULT, void *);
    } *vt;
    const GUID *iid;
};

static HRESULT STDMETHODCALLTYPE ui_web_done_query(ui_web_done *self, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &ui_web_iid_unknown) || IsEqualGUID(iid, self->iid) ? self : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE ui_web_view_done(ui_web_done *self, HRESULT hr, void *obj)
{
    if (FAILED(hr) || !obj) { ui_web.failed = TRUE; return S_OK; }
    ui_web.view = obj;
    ui_web.view->vt->AddRef(ui_web.view);
    ui_web.view->vt->put_IsVisible(ui_web.view, FALSE);
    if (ui_web.log) fprintf(stderr, "ui   browser of the start page ready after %lu ms\n", GetTickCount() - ui_web.t0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ui_web_env_done(ui_web_done *self, HRESULT hr, void *obj)
{
    static const __typeof__(*((ui_web_done *)0)->vt) vt =
        { ui_web_done_query, (void *)ui_web_one, (void *)ui_web_one, ui_web_view_done };
    static ui_web_done done = { (const void *)&vt, &ui_web_iid_view_done };

    if (FAILED(hr) || !obj) { ui_web.failed = TRUE; return S_OK; }
    ui_web.env = obj;
    ui_web.env->vt->AddRef(ui_web.env);
    if (FAILED(ui_web.env->vt->CreateController(ui_web.env, ui_web.parent, &done))) ui_web.failed = TRUE;
    return S_OK;
}

/* Handles messages until h is set (TRUE) or ms have passed. */
static BOOL ui_web_wait(HANDLE h, DWORD ms)
{
    DWORD start = GetTickCount(), gone;
    MSG msg;

    while (!ui_web.failed && (gone = GetTickCount() - start) < ms)
    {
        if (MsgWaitForMultipleObjects(h ? 1 : 0, &h, FALSE, ms - gone, QS_ALLINPUT) == WAIT_OBJECT_0 && h) return TRUE;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    return FALSE;
}

static DWORD WINAPI ui_web_thread(void *arg)
{
    static const __typeof__(*((ui_web_options *)0)->vt) opt_vt =
        { ui_web_opt_query, (void *)ui_web_one, (void *)ui_web_one, ui_web_opt_arguments, ui_web_opt_put,
          ui_web_opt_language, ui_web_opt_put, ui_web_opt_version, ui_web_opt_put, ui_web_opt_sign_on, ui_web_opt_put_sign_on };
    static ui_web_options options = { (const void *)&opt_vt };
    static const __typeof__(*((ui_web_done *)0)->vt) env_vt =
        { ui_web_done_query, (void *)ui_web_one, (void *)ui_web_one, ui_web_env_done };
    static ui_web_done env_done = { (const void *)&env_vt, &ui_web_iid_env_done };
    HMODULE loader = LoadLibraryW(L"WebView2Loader.dll");
    ui_web_create_fn create = loader ? (void *)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : NULL;

    if (!create || !ui_web_ole() || FAILED(ui_web.init(NULL, COINIT_APARTMENTTHREADED))) return 0;
    ui_web.parent = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", NULL, WS_POPUP, 0, 0, 1, 1, NULL, NULL,
                                    NULL, NULL);
    if (!ui_web.parent || FAILED(create(NULL, ui_web.folder, &options, (IUnknown *)&env_done))) ui_web.failed = TRUE;
    /* Messages must be handled all the time the view exists. */
    if (ui_web_wait(ui_web.asked, UI_WEB_GIVE_UP_MS)) ui_web_wait(NULL, UI_WEB_RELEASE_MS);
    if (ui_web.failed && ui_web.log) fprintf(stderr, "ui   browser of the start page did not start early\n");
    if (ui_web.view)
    {
        ui_web.view->vt->Close(ui_web.view);
        ui_web.view->vt->Release(ui_web.view);
    }
    if (ui_web.env) ui_web.env->vt->Release(ui_web.env);
    ui_web.failed = FALSE;
    ui_web_wait(NULL, 200);             /* what Close still has to do */
    if (ui_web.log) fprintf(stderr, "ui   early browser let go after %lu ms\n", GetTickCount() - ui_web.t0);
    if (ui_web.parent) DestroyWindow(ui_web.parent);
    ui_web.uninit();
    return 0;
}

static HRESULT STDAPICALLTYPE ui_web_create(const WCHAR *exe, const WCHAR *folder, ui_web_options *options, IUnknown *done)
{
    if (!InterlockedExchange(&ui_web.told, 1))
    {
        if (ui_web.log) fprintf(stderr, "ui   start page asks for its browser after %lu ms\n", GetTickCount() - ui_web.t0);
        if (ui_web.log && *ui_web.folder && (exe || !folder || _wcsicmp(folder, ui_web.folder)))
            fprintf(stderr, "ui   the early browser is of no use: Solid Edge wants another folder\n");
        if (ui_web.asked) SetEvent(ui_web.asked);
    }
    return ui_web.create(exe, folder, options, done);
}

/* As soon as the wrapper is loaded, also from DllMain: the thread starts to run once that is done. */
static void ui_web_start(void)
{
    WCHAR exe[MAX_PATH];
    const WCHAR *name;
    HANDLE t;
    DWORD n;

    if (!ui_web.on || InterlockedExchange(&ui_web.started, 1)) return;
    ui_web.t0 = GetTickCount();
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return;
    name = wcsrchr(exe, '\\');
    if (!name || _wcsicmp(name + 1, L"Edge.exe")) return;
    n = GetEnvironmentVariableW(L"APPDATA", ui_web.folder, MAX_PATH);
    if (!n || n + wcslen(UI_WEB_FOLDER) >= MAX_PATH || !GetUserDefaultLocaleName(ui_web.language, LOCALE_NAME_MAX_LENGTH))
    {
        *ui_web.folder = 0;
        return;
    }
    wcscat(ui_web.folder, UI_WEB_FOLDER);
    if (!(ui_web.asked = CreateEventW(NULL, TRUE, FALSE, NULL))) return;
    if ((t = CreateThread(NULL, 0, ui_web_thread, NULL, 0, NULL))) CloseHandle(t);
}

/* mod: jengine.dll with its imports resolved */
static void ui_web_patch(HMODULE mod)
{
    HMODULE loader = GetModuleHandleW(L"WebView2Loader.dll");

    if (!mod || !ui_web.on || !loader) return;
    ui_web.create = (void *)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
    if (ui_web.create)
        ui_patch_import(mod, "WebView2Loader.dll", "CreateCoreWebView2EnvironmentWithOptions", (void *)ui_web_create);
}

#endif
