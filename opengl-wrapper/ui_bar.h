/* The box to type a size opens before the command bar is laid out (docs/ui-idle.md).
 *
 * A click in Smart Dimension (i2d.dcx) changes groups of the command bar. JDisableEnableJRibbonUpdates holds back the layout
 * while it does so, and its destructor lets cmdspt.dll lay out the bar, which takes about 90 ms each time: up to twice per
 * click, and before the box opens. During a click in a view this destructor now only counts. The same call to cmdspt.dll
 * follows as soon as nothing else is waiting, after the box has been painted, and at the latest before the next key,
 * click or command, or UI_BAR_LATEST_MS after the click. */
#ifndef UI_BAR_H
#define UI_BAR_H

#include <windows.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_BAR_LATEST_MS 120
#define UI_BAR_DESTRUCTOR "??1JDisableEnableJRibbonUpdates@@QEAA@XZ"
#define UI_BAR_RESUME     "?ResumeUpdates@JRibbon@@SAXXZ"
#define UI_BAR_FOCUS_VIEW "?m_bSetFocusToViewWhenUpdating@JRibbon@@2_NA"

static struct
{
    BOOL on, log;
    void (WINAPI *destructor)(BYTE *);
    void (WINAPI *resume)(void);
    BYTE *focus_view;                   /* set: the next layout moves the focus to the view */
    HWND (WINAPI *SetFocus)(HWND);
    int in_click;
    int owed;                           /* layouts put off */
    DWORD since;
    HWND focus;                         /* who had it then */
    LONG put_off, done;
} ui_bar = { TRUE };

static BOOL ui_bar_ours(void) { return ui_bar.resume && ui_idle.tid && GetCurrentThreadId() == ui_idle.tid; }

/* what the destructor would have done */
static void ui_bar_flush(const char *why)
{
    LONGLONG t0;
    int n = ui_bar.owed, i;

    if (!n || !ui_bar_ours()) return;
    ui_bar.owed = 0;
    t0 = ui_idle_now();
    /* Something has taken the focus since, the box as a rule. It keeps it. */
    if (ui_bar.focus_view && *ui_bar.focus_view && GetFocus() != ui_bar.focus) *ui_bar.focus_view = 0;
    for (i = 0; i < n; i++) ui_bar.resume();
    ui_bar.done += n;
    if (ui_bar.log)
    {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        fprintf(stderr, "ui   command bar laid out %lu ms after the click asked for it (%d, %s), took %.1f\n",
                GetTickCount() - ui_bar.since, n, why, (double)(ui_idle_now() - t0) * 1000.0 / (double)f.QuadPart);
    }
}

/* i2d.dcx: the object holds one bool, whether it held back updates */
static void WINAPI ui_bar_destructor(BYTE *self)
{
    if (!ui_bar.on || !ui_bar.in_click || !ui_bar_ours() || !*self) { ui_bar.destructor(self); return; }
    if (!ui_bar.owed++)
    {
        ui_bar.since = GetTickCount();
        ui_bar.focus = GetFocus();
    }
    ui_bar.put_off++;
}

/* The command bar and what it stands in are ToolkitPro windows. */
static BOOL ui_bar_inside(HWND hwnd)
{
    char cls[8];
    for (; hwnd && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD); hwnd = GetAncestor(hwnd, GA_PARENT))
        if (GetClassNameA(hwnd, cls, sizeof(cls)) && !strncmp(cls, "XTP", 3)) return TRUE;
    return hwnd && GetClassNameA(hwnd, cls, sizeof(cls)) && !strncmp(cls, "XTP", 3);
}

/* A field of the command bar that is hidden until the layout gets it first. The box for the size sets the focus to its own
 * hidden field while it is being created, and that must not bring the layout forward. */
static HWND WINAPI ui_bar_SetFocus(HWND hwnd)
{
    if (ui_bar.owed && hwnd && ui_bar_ours() && !IsWindowVisible(hwnd) && ui_bar_inside(hwnd)) ui_bar_flush("focus");
    return ui_bar.SetFocus(hwnd);
}

/* Around each message of the UI thread. Returns the state to hand to ui_bar_end. */
static int ui_bar_begin(const MSG *msg)
{
    int before = ui_bar.in_click;
    char cls[16] = "";

    if (!msg || !ui_bar_ours()) return before;
    if (ui_bar.owed)
    {
        UINT m = msg->message;
        if ((m >= WM_KEYFIRST && m <= WM_KEYLAST) || m == WM_COMMAND || m == WM_SYSCOMMAND || m == WM_CLOSE ||
            (m >= WM_NCLBUTTONDOWN && m <= WM_NCMBUTTONDBLCLK) ||
            (m > WM_MOUSEMOVE && m <= WM_MOUSELAST && m != WM_LBUTTONUP))
            ui_bar_flush("input");
        else if (m != WM_PAINT && GetTickCount() - ui_bar.since >= UI_BAR_LATEST_MS)
            ui_bar_flush("time");
    }
    ui_bar.in_click = (msg->message == WM_LBUTTONDOWN || msg->message == WM_LBUTTONUP) && msg->hwnd &&
                      GetClassNameA(msg->hwnd, cls, sizeof(cls)) && !strncmp(cls, "Jupiter", 7);
    return before;
}

static void ui_bar_end(int before)
{
    if (ui_bar_ours()) ui_bar.in_click = before;
}

/* The message loop is about to wait for a message. */
static void ui_bar_idle(void)
{
    MSG next;
    if (ui_bar.owed && ui_bar_ours() && !PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE)) ui_bar_flush("idle");
}

/* mod: i2d.dcx with its imports resolved */
static void ui_bar_patch(HMODULE mod)
{
    static const WCHAR *const focus[] = { L"mfc140u.dll", L"cmdspt.dll", L"control.dll", L"i2d.dcx" };
    HMODULE cmd = GetModuleHandleW(L"cmdspt.dll");
    void *real = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetFocus"), *old;
    int i;

    if (!mod || !cmd || !ui_bar.on || ui_bar.resume) return;
    ui_bar.destructor = (void *)GetProcAddress(cmd, UI_BAR_DESTRUCTOR);
    ui_bar.focus_view = (BYTE *)GetProcAddress(cmd, UI_BAR_FOCUS_VIEW);
    ui_bar.SetFocus = real;
    if (!ui_bar.destructor || !ui_bar.focus_view || !GetProcAddress(cmd, UI_BAR_RESUME)) return;
    if (!ui_patch_import(mod, "cmdspt.dll", UI_BAR_DESTRUCTOR, (void *)ui_bar_destructor)) return;
    ui_bar.resume = (void *)GetProcAddress(cmd, UI_BAR_RESUME);
    for (i = 0; i < 4; i++)
    {
        HMODULE m = GetModuleHandleW(focus[i]);
        old = m ? ui_patch_import(m, "user32.dll", "SetFocus", (void *)ui_bar_SetFocus) : NULL;
        if (old && old != real) ui_patch_import(m, "user32.dll", "SetFocus", old);
    }
}

#endif
