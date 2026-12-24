/* The first big tooltip opens as quickly as later ones (docs/ui-idle.md).
 *
 * Solid Edge shows its enhanced tooltips with the web browser control, which is Gecko in Wine. The first page with pictures
 * or a video in a session takes about 300 ms on the UI thread, a third of it in one piece, because Gecko starts its fonts,
 * pictures and video then. Later pages take 50 to 150 ms. So load one of the tooltip pages once, in a window that is never
 * shown, while nobody is using the mouse or keyboard, and throw it away. What Gecko started stays. */
#ifndef UI_WARM_H
#define UI_WARM_H

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <exdisp.h>
#include <stddef.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_WARM_AFTER_MS 3000   /* after the message loop first had nothing to do */
#define UI_WARM_REST_MS  1000   /* without mouse or keyboard */
#define UI_WARM_KEEP_MS  1500   /* the video starts after the page is complete */
#define UI_WARM_LIMIT_MS 20000
#define UI_WARM_TICK_MS  500
#define UI_WARM_FOLDER L"ResDLLs\\0009\\tooltips\\"
#define UI_WARM_PAGE   L"commands_2bend_corner.html"   /* has a picture and a video */
#define UI_WARM_KEY    L"Software\\Siemens\\Solid Edge\\Version 226\\ToolbarSettings"

enum { UI_WARM_NEW, UI_WARM_WAIT, UI_WARM_LOADING, UI_WARM_LOADED, UI_WARM_DONE };

static struct
{
    BOOL on, log;
    int state;
    DWORD since;                       /* of the state */
    UINT_PTR timer;
    const WCHAR *page;                 /* NULL: found next to the program */
    HWND hwnd;
    IWebBrowser2 *web;
    BOOL busy;
    void (*next)(void);                /* what else waits for the message loop to have nothing to do */
} ui_warm = { TRUE };

/* {8856F961-340A-11D0-A96B-00C04FD705A2}, and the interfaces used here: no uuid library needed */
static const GUID ui_warm_clsid = { 0x8856f961, 0x340a, 0x11d0, { 0xa9, 0x6b, 0x00, 0xc0, 0x4f, 0xd7, 0x05, 0xa2 } };
static const GUID ui_warm_web2 = { 0xd30c1661, 0xcdaf, 0x11d0, { 0x8a, 0x3e, 0x00, 0xc0, 0x4f, 0xc9, 0xe2, 0x6e } };
#define UI_WARM_OLE(n) { n, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } }
static const GUID ui_warm_unknown = UI_WARM_OLE(0), ui_warm_object = UI_WARM_OLE(0x112), ui_warm_client = UI_WARM_OLE(0x118),
                  ui_warm_window = UI_WARM_OLE(0x114), ui_warm_place = UI_WARM_OLE(0x119);

/* ---- the least a control asks of its container; one static object, so references are not counted ---- */
static HRESULT WINAPI ui_warm_query(void *self, REFIID iid, void **out);
static ULONG WINAPI ui_warm_ref(void *self) { return 2; }
static HRESULT WINAPI ui_warm_ok(void *self) { return S_OK; }
static HRESULT WINAPI ui_warm_ok1(void *self, void *a) { return S_OK; }
static HRESULT WINAPI ui_warm_no1(void *self, void *a) { return E_NOTIMPL; }
static HRESULT WINAPI ui_warm_no2(void *self, void *a, void *b) { return E_NOTIMPL; }
static HRESULT WINAPI ui_warm_false2(void *self, void *a, WORD b) { return S_FALSE; }
static HRESULT WINAPI ui_warm_ok3(void *self, void *a, void *b, void *c) { return S_OK; }
static HRESULT WINAPI ui_warm_moniker(void *self, DWORD a, DWORD b, void **m) { *m = NULL; return E_NOTIMPL; }
static HRESULT WINAPI ui_warm_container(void *self, void **c) { *c = NULL; return E_NOINTERFACE; }
static HRESULT WINAPI ui_warm_hwnd(void *self, HWND *hwnd) { *hwnd = ui_warm.hwnd; return S_OK; }
static HRESULT WINAPI ui_warm_context(void *self, void **frame, void **doc, RECT *pos, RECT *clip, OLEINPLACEFRAMEINFO *info);

static const void *const ui_warm_client_vt[] = {
    ui_warm_query, ui_warm_ref, ui_warm_ref, ui_warm_ok /* SaveObject */, ui_warm_moniker, ui_warm_container,
    ui_warm_ok /* ShowObject */, ui_warm_ok1 /* OnShowWindow */, ui_warm_ok /* RequestNewObjectLayout */ };
static const void *const ui_warm_place_vt[] = {
    ui_warm_query, ui_warm_ref, ui_warm_ref, ui_warm_hwnd, ui_warm_ok1 /* ContextSensitiveHelp */,
    ui_warm_ok /* CanInPlaceActivate */, ui_warm_ok /* OnInPlaceActivate */, ui_warm_ok /* OnUIActivate */, ui_warm_context,
    ui_warm_ok1 /* Scroll */, ui_warm_ok1 /* OnUIDeactivate */, ui_warm_ok /* OnInPlaceDeactivate */,
    ui_warm_ok /* DiscardUndoState */, ui_warm_ok /* DeactivateAndUndo */, ui_warm_ok1 /* OnPosRectChange */ };
static const void *const ui_warm_frame_vt[] = {
    ui_warm_query, ui_warm_ref, ui_warm_ref, ui_warm_hwnd, ui_warm_ok1 /* ContextSensitiveHelp */, ui_warm_no1 /* GetBorder */,
    ui_warm_no1 /* RequestBorderSpace */, ui_warm_no1 /* SetBorderSpace */, ui_warm_ok3 /* SetActiveObject: ignores the rest */,
    ui_warm_no2 /* InsertMenus */, ui_warm_ok3 /* SetMenu */, ui_warm_ok1 /* RemoveMenus */, ui_warm_ok1 /* SetStatusText */,
    ui_warm_ok1 /* EnableModeless */, ui_warm_false2 /* TranslateAccelerator */ };
static const void *const *ui_warm_client_obj = ui_warm_client_vt, *const *ui_warm_place_obj = ui_warm_place_vt,
                  *const *ui_warm_frame_obj = ui_warm_frame_vt;

static HRESULT WINAPI ui_warm_query(void *self, REFIID iid, void **out)
{
    *out = NULL;
    if (self == &ui_warm_frame_obj) return E_NOINTERFACE;
    if (!memcmp(iid, &ui_warm_unknown, sizeof(GUID)) || !memcmp(iid, &ui_warm_client, sizeof(GUID))) *out = &ui_warm_client_obj;
    else if (!memcmp(iid, &ui_warm_window, sizeof(GUID)) || !memcmp(iid, &ui_warm_place, sizeof(GUID))) *out = &ui_warm_place_obj;
    return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI ui_warm_context(void *self, void **frame, void **doc, RECT *pos, RECT *clip, OLEINPLACEFRAMEINFO *info)
{
    *frame = &ui_warm_frame_obj;
    *doc = NULL;
    GetClientRect(ui_warm.hwnd, pos);
    *clip = *pos;
    info->fMDIApp = FALSE;
    info->hwndFrame = ui_warm.hwnd;
    info->haccel = NULL;
    info->cAccelEntries = 0;
    return S_OK;
}

static BOOL ui_warm_page(WCHAR *path, DWORD max)
{
    WCHAR *p;
    DWORD n, val = 0, size = sizeof(val);

    if (ui_warm.page) { lstrcpynW(path, ui_warm.page, max); return TRUE; }
    /* with plain tooltips Solid Edge never needs Gecko for them */
    if (!RegGetValueW(HKEY_CURRENT_USER, UI_WARM_KEY, L"EnhancedToolTips", RRF_RT_REG_DWORD, NULL, &val, &size) && !val) return FALSE;
    n = GetModuleFileNameW(NULL, path, max);
    if (!n || n >= max || !(p = wcsrchr(path, '\\'))) return FALSE;
    if ((p - path) + 1 + wcslen(UI_WARM_FOLDER UI_WARM_PAGE) >= max) return FALSE;
    wcscpy(p + 1, UI_WARM_FOLDER UI_WARM_PAGE);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL ui_warm_load(void)
{
    HMODULE ole = LoadLibraryW(L"ole32.dll"), aut = LoadLibraryW(L"oleaut32.dll");   /* loaded by Solid Edge anyway */
    HRESULT (WINAPI *create)(REFCLSID, LPUNKNOWN, DWORD, REFIID, void **) =
        ole ? (void *)GetProcAddress(ole, "CoCreateInstance") : NULL;
    BSTR (WINAPI *alloc)(const OLECHAR *) = aut ? (void *)GetProcAddress(aut, "SysAllocString") : NULL;
    void (WINAPI *release)(BSTR) = aut ? (void *)GetProcAddress(aut, "SysFreeString") : NULL;
    WCHAR path[MAX_PATH];
    IOleObject *obj = NULL;
    VARIANT none;
    RECT r;
    BSTR url;
    HRESULT hr;

    if (!create || !alloc || !release || !ui_warm_page(path, MAX_PATH)) return FALSE;
    /* as large as a tooltip; never shown */
    ui_warm.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Static", NULL, WS_POPUP | WS_CLIPCHILDREN,
                                   0, 0, 1160, 968, NULL, NULL, NULL, NULL);
    if (!ui_warm.hwnd) return FALSE;
    if (FAILED(create(&ui_warm_clsid, NULL, CLSCTX_INPROC_SERVER, &ui_warm_object, (void **)&obj))) return FALSE;
    GetClientRect(ui_warm.hwnd, &r);
    hr = IOleObject_SetClientSite(obj, (IOleClientSite *)&ui_warm_client_obj);
    if (SUCCEEDED(hr)) hr = IOleObject_DoVerb(obj, OLEIVERB_INPLACEACTIVATE, NULL, (IOleClientSite *)&ui_warm_client_obj, 0,
                                             ui_warm.hwnd, &r);
    if (SUCCEEDED(hr)) hr = IOleObject_QueryInterface(obj, &ui_warm_web2, (void **)&ui_warm.web);
    if (FAILED(hr)) { IOleObject_Close(obj, OLECLOSE_NOSAVE); IOleObject_SetClientSite(obj, NULL); ui_warm.web = NULL; }
    IOleObject_Release(obj);
    if (!ui_warm.web) return FALSE;
    IWebBrowser2_put_Silent(ui_warm.web, VARIANT_TRUE);
    memset(&none, 0, sizeof(none));
    url = alloc(path);
    hr = url ? IWebBrowser2_Navigate(ui_warm.web, url, &none, &none, &none, &none) : E_OUTOFMEMORY;
    release(url);
    return SUCCEEDED(hr);
}

static void ui_warm_close(void)
{
    IOleObject *obj;
    if (ui_warm.web)
    {
        if (SUCCEEDED(IWebBrowser2_QueryInterface(ui_warm.web, &ui_warm_object, (void **)&obj)))
        {
            IOleObject_Close(obj, OLECLOSE_NOSAVE);
            IOleObject_SetClientSite(obj, NULL);
            IOleObject_Release(obj);
        }
        IWebBrowser2_Release(ui_warm.web);
        ui_warm.web = NULL;
    }
    if (ui_warm.hwnd) DestroyWindow(ui_warm.hwnd);
    ui_warm.hwnd = NULL;
}

/* no mouse or keyboard for a while, no menu open, no button held */
static BOOL ui_warm_rest(void)
{
    LASTINPUTINFO in = { sizeof(in) };
    GUITHREADINFO gui = { sizeof(gui) };
    if (GetLastInputInfo(&in) && GetTickCount() - in.dwTime < UI_WARM_REST_MS) return FALSE;
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &gui)) return FALSE;
    return !gui.hwndCapture && !(gui.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}

static void CALLBACK ui_warm_tick(HWND hwnd, UINT msg, UINT_PTR id, DWORD time) {}   /* only wakes the message loop */

static void ui_warm_set(int state) { ui_warm.state = state; ui_warm.since = GetTickCount(); }

/* The message loop of jengine.dll is about to wait for a message. */
static void ui_warm_idle(void)
{
    LONGLONG t0;
    LARGE_INTEGER f;
    READYSTATE ready;
    MSG next;
    const char *did = NULL;

    if (ui_warm.next) ui_warm.next();
    if (!ui_warm.on || ui_warm.busy || ui_warm.state == UI_WARM_DONE || !ui_idle.tid || GetCurrentThreadId() != ui_idle.tid) return;
    if (ui_warm.state == UI_WARM_NEW)
    {
        ui_warm_set(UI_WARM_WAIT);
        ui_warm.timer = SetTimer(NULL, 0, UI_WARM_TICK_MS, ui_warm_tick);
        if (!ui_warm.timer) ui_warm_set(UI_WARM_DONE);
        return;
    }
    if (PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE)) return;
    ui_warm.busy = TRUE;
    t0 = ui_idle_now();
    switch (ui_warm.state)
    {
    case UI_WARM_WAIT:
        if (GetTickCount() - ui_warm.since < UI_WARM_AFTER_MS || !ui_warm_rest()) break;
        ui_warm_set(ui_warm_load() ? UI_WARM_LOADING : UI_WARM_DONE);
        did = ui_warm.state == UI_WARM_LOADING ? "loading" : "not loaded";
        break;
    case UI_WARM_LOADING:
        if (SUCCEEDED(IWebBrowser2_get_ReadyState(ui_warm.web, &ready)) && ready == READYSTATE_COMPLETE)
        {
            if (ui_warm.log) fprintf(stderr, "ui   tooltip page ready after %lu ms\n", GetTickCount() - ui_warm.since);
            ui_warm_set(UI_WARM_LOADED);
        }
        else if (GetTickCount() - ui_warm.since >= UI_WARM_LIMIT_MS) ui_warm_set(UI_WARM_DONE);
        break;
    case UI_WARM_LOADED:
        if (GetTickCount() - ui_warm.since < UI_WARM_KEEP_MS || !ui_warm_rest()) break;
        ui_warm_set(UI_WARM_DONE);
        did = "closed";
        break;
    }
    if (ui_warm.state == UI_WARM_DONE)
    {
        KillTimer(NULL, ui_warm.timer);
        ui_warm_close();
    }
    if (did && ui_warm.log && QueryPerformanceFrequency(&f))
        fprintf(stderr, "ui   tooltip page %s, took %.1f\n", did, (double)(ui_idle_now() - t0) * 1000.0 / (double)f.QuadPart);
    ui_warm.busy = FALSE;
}

/* After ui_idle_waiting has been set. */
static void ui_warm_init(void)
{
    ui_warm.next = ui_idle_waiting;
    ui_idle_waiting = ui_warm_idle;
}

#endif
