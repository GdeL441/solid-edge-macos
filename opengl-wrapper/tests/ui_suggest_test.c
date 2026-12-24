/* The list of Wine's autocomplete under a rich edit control: font, row height and width without and with ui_suggest.h.
 *   ui_suggest_test.exe [seconds to keep the window with the list on the screen] */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <shlobj.h>
#include <shldisp.h>
#include "../ui_suggest.h"

static const GUID auto_complete = { 0x00bb2763, 0x6a77, 0x11d0, { 0xa5, 0x35, 0x00, 0xc0, 0x4f, 0xd7, 0xd0, 0x62 } };
static const WCHAR *const names[] = { L"Keypoint", L"Keypoint Curve", L"KeyShot Options", L"Key in a longer name of a tool", L"KeyShot" };
static ULONG at;
static HRESULT WINAPI q(IEnumString *e, REFIID iid, void **out)
{
    *out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumString) ? e : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI ref(IEnumString *e) { return 2; }
static HRESULT WINAPI next(IEnumString *e, ULONG n, LPOLESTR *out, ULONG *got)
{
    ULONG i = 0;
    for (; i < n && at < ARRAYSIZE(names); i++, at++)
    {
        out[i] = CoTaskMemAlloc((wcslen(names[at]) + 1) * sizeof(WCHAR));
        wcscpy(out[i], names[at]);
    }
    if (got) *got = i;
    return i == n ? S_OK : S_FALSE;
}
static HRESULT WINAPI skip(IEnumString *e, ULONG n) { at += n; return S_OK; }
static HRESULT WINAPI reset(IEnumString *e) { at = 0; return S_OK; }
static HRESULT WINAPI clone(IEnumString *e, IEnumString **out) { return E_NOTIMPL; }
static IEnumStringVtbl vt = { q, ref, ref, next, skip, reset, clone };
static IEnumString en = { &vt };

static HWND found;
static BOOL CALLBACK look(HWND hwnd, LPARAM lp)
{
    HWND l = FindWindowExW(hwnd, NULL, L"ListBox", NULL);
    if (l && IsWindowVisible(hwnd)) found = l;
    return TRUE;
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG m;
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(5);
    }
}

static HWND run(const WCHAR *cls, int twips, HWND *top, HWND *box)
{
    IAutoComplete2 *ac;
    CHARFORMAT2W cf;
    HWND edit;
    *top = CreateWindowW(L"Static", L"", WS_POPUP | WS_VISIBLE, 500, 20, 500, 400, NULL, NULL, NULL, NULL);
    *box = edit = CreateWindowW(cls, L"", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 10, 230, 40, *top, NULL, NULL, NULL);
    memset(&cf, 0, sizeof(cf));
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_SIZE | CFM_FACE;
    cf.yHeight = twips;
    wcscpy(cf.szFaceName, L"DejaVu Sans");
    SendMessageW(edit, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_CHANGE);
    if (CoCreateInstance(&auto_complete, NULL, CLSCTX_INPROC_SERVER, &IID_IAutoComplete2, (void **)&ac)) return NULL;
    IAutoComplete2_Init(ac, edit, (IUnknown *)&en, NULL, NULL);
    IAutoComplete2_SetOptions(ac, ACO_AUTOSUGGEST);
    SetForegroundWindow(*top);
    SetFocus(edit);
    PostMessageW(edit, WM_KEYDOWN, 'K', 0x250001);
    PostMessageW(edit, WM_KEYUP, 'K', 0xc0250001);
    pump(700);
    found = NULL;
    EnumThreadWindows(GetCurrentThreadId(), look, 0);
    return found;
}

static int bad;
static void check(BOOL ok, const char *what) { printf("%s: %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }

static void show(const char *name, HWND l, int *row, int *width, HFONT *font)
{
    RECT r = { 0 };
    LOGFONTW lf = { 0 };
    *font = l ? (HFONT)SendMessageW(l, WM_GETFONT, 0, 0) : NULL;
    if (*font) GetObjectW(*font, sizeof(lf), &lf);
    if (l) GetWindowRect(GetParent(l), &r);
    *row = l ? SendMessageW(l, LB_GETITEMHEIGHT, 0, 0) : 0;
    *width = r.right - r.left;
    printf("%s: list %s, font %ld %ls, row %d, width %d\n", name, l ? "shown" : "MISSING", lf.lfHeight, lf.lfFaceName, *row, *width);
}

int main(int argc, char **argv)
{
    int row, row2, width, dpi;
    HWND l, top, box;
    HFONT font;
    HDC hdc;

    CoInitialize(NULL);
    LoadLibraryW(L"msftedit.dll");
    hdc = GetDC(NULL);
    dpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);
    ui_suggest.log = TRUE;
    ui_suggest_patch(GetModuleHandleW(L"shell32.dll") ? GetModuleHandleW(L"shell32.dll") : LoadLibraryW(L"shell32.dll"));

    ui_suggest.on = FALSE;
    l = run(L"RichEdit50W", 180, &top, &box);
    show("rich edit, off", l, &row, &width, &font);
    check(l && !font, "without the change the list has no font");
    if (argc > 1) pump(atoi(argv[1]) * 1000);
    DestroyWindow(top);

    ui_suggest.on = TRUE;
    l = run(L"RichEdit50W", 180, &top, &box);
    show("rich edit 9 pt", l, &row, &width, &font);
    check(font && font == ui_suggest.font && row >= MulDiv(9, dpi, 72), "the list has the font of the box and rows that fit");
    check(width > 230, "the list is wide enough for longer names");
    if (argc > 1) pump(atoi(argv[1]) * 1000);
    DestroyWindow(top);

    l = run(L"RichEdit50W", 360, &top, &box);
    show("rich edit 18 pt", l, &row2, &width, &font);
    check(row2 > row * 3 / 2, "a box with larger text gives a larger list");
    DestroyWindow(top);

    l = run(L"Edit", 180, &top, &box);
    show("plain edit", l, &row, &width, &font);
    check(l && !font && width == 230, "a list under a plain edit control is left alone");
    DestroyWindow(top);
    return bad != 0;
}
