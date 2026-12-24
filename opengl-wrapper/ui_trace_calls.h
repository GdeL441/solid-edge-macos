/* Part of MEMDC_GL_TRACE_UI=1: which Windows calls of the user interface libraries take the time of a slow message.
 * Only patched in when the timeline is on. A message of UI_CALLS_LONG_MS or more gets a line per kind of call with how many
 * there were, the time they took without calls inside them, and with them; a single long call also gets a call stack. */
#ifndef UI_TRACE_CALLS_H
#define UI_TRACE_CALLS_H

#include "ui_trace.h"
#include "ui_idle.h"

#define UI_CALLS_LONG_MS  30.0
#define UI_CALLS_ONE_MS   5.0
#define UI_CALLS_DEPTH    64

/* name, dll, return type, parameters, arguments, window or NULL, message number or 0 */
#define UI_CALLS(X) \
    X(SetWindowPos, "user32.dll", BOOL, (HWND h, HWND a, int x, int y, int w, int v, UINT f), (h, a, x, y, w, v, f), h, f) \
    X(MoveWindow, "user32.dll", BOOL, (HWND h, int x, int y, int w, int v, BOOL r), (h, x, y, w, v, r), h, 0) \
    X(ShowWindow, "user32.dll", BOOL, (HWND h, int c), (h, c), h, c) \
    X(SendMessageW, "user32.dll", LRESULT, (HWND h, UINT m, WPARAM w, LPARAM l), (h, m, w, l), h, m) \
    X(RedrawWindow, "user32.dll", BOOL, (HWND h, const RECT *r, HRGN g, UINT f), (h, r, g, f), h, f) \
    X(UpdateWindow, "user32.dll", BOOL, (HWND h), (h), h, 0) \
    X(InvalidateRect, "user32.dll", BOOL, (HWND h, const RECT *r, BOOL e), (h, r, e), h, 0) \
    X(DeferWindowPos, "user32.dll", HDWP, (HDWP d, HWND h, HWND a, int x, int y, int w, int v, UINT f), \
      (d, h, a, x, y, w, v, f), h, f) \
    X(EndDeferWindowPos, "user32.dll", BOOL, (HDWP d), (d), NULL, 0) \
    X(SetWindowRgn, "user32.dll", int, (HWND h, HRGN g, BOOL r), (h, g, r), h, 0) \
    X(SetScrollInfo, "user32.dll", int, (HWND h, int b, LPCSCROLLINFO s, BOOL r), (h, b, s, r), h, 0) \
    X(EnableWindow, "user32.dll", BOOL, (HWND h, BOOL e), (h, e), h, 0) \
    X(DestroyWindow, "user32.dll", BOOL, (HWND h), (h), h, 0) \
    X(CreateWindowExW, "user32.dll", HWND, (DWORD e, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int w, int v, HWND p, \
      HMENU m, HINSTANCE i, LPVOID l), (e, c, n, s, x, y, w, v, p, m, i, l), NULL, 0) \
    X(DrawTextW, "user32.dll", int, (HDC d, LPCWSTR s, int n, LPRECT r, UINT f), (d, s, n, r, f), NULL, f) \
    X(GetTextExtentPoint32W, "gdi32.dll", BOOL, (HDC d, LPCWSTR s, int n, LPSIZE z), (d, s, n, z), NULL, 0) \
    X(CreateFontIndirectW, "gdi32.dll", HFONT, (const LOGFONTW *f), (f), NULL, 0) \
    X(GetWindow, "user32.dll", HWND, (HWND h, UINT c), (h, c), NULL, c) \
    X(GetWindowRect, "user32.dll", BOOL, (HWND h, LPRECT r), (h, r), NULL, 0) \
    X(GetDC, "user32.dll", HDC, (HWND h), (h), NULL, 0) \
    X(RegOpenKeyExW, "advapi32.dll", LSTATUS, (HKEY k, LPCWSTR s, DWORD o, REGSAM a, PHKEY r), (k, s, o, a, r), NULL, 0) \
    X(RegQueryValueExW, "advapi32.dll", LSTATUS, (HKEY k, LPCWSTR n, LPDWORD r, LPDWORD t, LPBYTE d, LPDWORD z), \
      (k, n, r, t, d, z), NULL, 0) \
    X(RegEnumValueW, "advapi32.dll", LSTATUS, (HKEY k, DWORD i, LPWSTR n, LPDWORD l, LPDWORD r, LPDWORD t, LPBYTE d, \
      LPDWORD z), (k, i, n, l, r, t, d, z), NULL, 0) \
    X(RegCloseKey, "advapi32.dll", LSTATUS, (HKEY k), (k), NULL, 0)

enum
{
#define X(name, dll, ret, params, args, hwnd, detail) UI_CALL_##name,
    UI_CALLS(X)
#undef X
    UI_CALL_EVENTS,                     /* the wrapper's own work on window events */
    UI_CALL_COUNT
};

static const char *const ui_call_names[] = {
#define X(name, dll, ret, params, args, hwnd, detail) #name,
    UI_CALLS(X)
#undef X
    "window events"
};

static struct
{
    struct { LONG n; LONGLONG self, all; } c[UI_CALL_COUNT];
    struct { LONGLONG t0, inside; } open[UI_CALLS_DEPTH];
    int depth;
} ui_calls;

static BOOL ui_call_begin(void)
{
    if (!ui_trace_here() || !(ui_trace.depth || ui_trace.got) || ui_calls.depth >= UI_CALLS_DEPTH) return FALSE;
    ui_calls.open[ui_calls.depth].inside = 0;
    ui_calls.open[ui_calls.depth++].t0 = ui_trace_now();
    return TRUE;
}

static void ui_call_end(int k, HWND hwnd, UINT detail)
{
    DWORD err = GetLastError();
    LONGLONG took;

    if (!ui_calls.depth) return;
    took = ui_trace_now() - ui_calls.open[--ui_calls.depth].t0;
    ui_calls.c[k].n++;
    ui_calls.c[k].all += took;
    ui_calls.c[k].self += took - ui_calls.open[ui_calls.depth].inside;
    if (ui_calls.depth) ui_calls.open[ui_calls.depth - 1].inside += took;
    if (ui_trace_ms(took) >= UI_CALLS_ONE_MS)
    {
        char cls[48] = "";
        RECT rc = { 0 };
        if (hwnd) { GetClassNameA(hwnd, cls, sizeof(cls)); GetWindowRect(hwnd, &rc); }
        ui_trace_line();
        ui_trace_text("%*scall %s %x %s %ldx%ld took %.1f, %.1f of it in calls inside", ui_calls.depth, "", ui_call_names[k],
                      detail, cls, rc.right - rc.left, rc.bottom - rc.top, ui_trace_ms(took),
                      ui_trace_ms(ui_calls.open[ui_calls.depth].inside));
        ui_trace_stack();
    }
    SetLastError(err);
}

/* before and after a message on the main level */
static void ui_calls_reset(void)
{
    if (!ui_trace_here() || ui_trace.depth != 1 || ui_trace.got) return;     /* got: already counting */
    memset(ui_calls.c, 0, sizeof(ui_calls.c));
    ui_calls.depth = 0;
}

static void ui_calls_write(void)
{
    int k;
    ui_trace_line();
    ui_trace_text("calls (number, ms alone, ms with calls inside):");
    for (k = 0; k < UI_CALL_COUNT; k++)
        if (ui_trace_ms(ui_calls.c[k].self) >= 0.5)
            ui_trace_text(" %s %ld %.1f %.1f;", ui_call_names[k], ui_calls.c[k].n, ui_trace_ms(ui_calls.c[k].self),
                          ui_trace_ms(ui_calls.c[k].all));
    ui_trace_text("\n");
}

static void ui_calls_report(void)
{
    if (!ui_trace_here() || ui_trace.depth != 1 || ui_trace.got ||
        ui_trace_ms(ui_trace_now() - ui_trace.msg[0].t0) < UI_CALLS_LONG_MS) return;
    ui_calls_write();
}

/* the same for a message on its whole way through the main loop */
static void ui_calls_loop(BOOL start)
{
    if (!start) { ui_calls_write(); return; }
    memset(ui_calls.c, 0, sizeof(ui_calls.c));
    ui_calls.depth = 0;
}

#define X(name, dll, ret, params, args, hwnd, detail) \
    static ret (WINAPI *ui_real_##name) params; \
    static ret WINAPI ui_timed_##name params \
    { \
        BOOL timed = ui_call_begin(); \
        ret result = ui_real_##name args; \
        if (timed) ui_call_end(UI_CALL_##name, hwnd, (UINT)(detail)); \
        return result; \
    }
UI_CALLS(X)
#undef X

/* mod: a module with its imports resolved. An import that something else has redirected already stays as it is. */
static void ui_calls_patch(HMODULE mod)
{
    if (!mod || !ui_trace.on) return;
#define X(name, dll, ret, params, args, hwnd, detail) \
    { \
        void *real = (void *)GetProcAddress(GetModuleHandleA(dll), #name), *old; \
        if (real) \
        { \
            ui_real_##name = real; \
            old = ui_patch_import(mod, dll, #name, (void *)ui_timed_##name); \
            if (old && old != real) ui_patch_import(mod, dll, #name, old); \
        } \
    }
    UI_CALLS(X)
#undef X
}

#endif
