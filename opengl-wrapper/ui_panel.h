/* The command bar of a part command changes in one go (docs/ui-idle.md).
 *
 * When the distance of an Extrude goes to the other side of the sketch, partDcx.dll adds or removes a group (Thin Wall).
 * control.dll lays the bar out and paints it at its old height, with a scroll bar if it no longer fits, up to three times.
 * The message that gives the window its new height is only posted, and all of it is painted once more after that: 0.1 to
 * 0.2 s in which the whole bar flickers.
 *
 * From the first change until that message has been handled, the panel inside the bar (XTPTaskPanel) draws nothing
 * (WM_SETREDRAW), so its old picture stays. Then it is painted once. WM_SETREDRAW works by taking away WS_VISIBLE, and Solid
 * Edge leaves out what is not visible when it lays out the bar, so its modules are told the panel is visible meanwhile. */
#ifndef UI_PANEL_H
#define UI_PANEL_H

#include <windows.h>
#include <stdio.h>
#include "ui_idle.h"
#include "ui_echo.h"

#define UI_PANEL_LATEST_MS 300          /* for a message loop that is not Solid Edge's own */
#define UI_PANEL_HWND 0x2b0             /* JCommandBar: the window of its JTaskPanel; the class name is checked */
#define UI_PANEL_ADD_CALLBACK "?AddGroup@JCommandBar@@QEAAJP6AXW4CommandBarGroupEvent@@HPEAX@Z1PEAUHINSTANCE__@@IPEB_WHHHHHH@Z"
#define UI_PANEL_ADD_WINDOW   "?AddGroup@JCommandBar@@QEAAJPEAVCWnd@@HHPEAUHINSTANCE__@@IPEB_WHHHHHH@Z"
#define UI_PANEL_REMOVE       "?RemoveGroup@JCommandBar@@QEAAJHH@Z"

typedef LONG (WINAPI *ui_panel_add_callback_fn)(BYTE *, void *, void *, HINSTANCE, UINT, const WCHAR *,
                                                int, int, int, int, int, int);
typedef LONG (WINAPI *ui_panel_add_window_fn)(BYTE *, void *, int, int, HINSTANCE, UINT, const WCHAR *,
                                              int, int, int, int, int, int);
typedef LONG (WINAPI *ui_panel_remove_fn)(BYTE *, int, int);

static struct
{
    BOOL on, log;
    ui_panel_add_callback_fn add_callback;
    ui_panel_add_window_fn add_window;
    ui_panel_remove_fn remove;
    BOOL (WINAPI *IsWindowVisible)(HWND);
    HWND held;
    UINT_PTR timer;
    DWORD since;
    LONG holds;
} ui_panel = { TRUE };

static BOOL ui_panel_ours(void) { return ui_panel.on && ui_idle.tid && GetCurrentThreadId() == ui_idle.tid; }

static void ui_panel_release(const char *why)
{
    HWND hwnd = ui_panel.held, root;

    if (!hwnd || !ui_panel_ours()) return;
    ui_panel.held = NULL;
    if (ui_panel.timer) KillTimer(NULL, ui_panel.timer);
    ui_panel.timer = 0;
    if (!IsWindow(hwnd)) return;
    DefWindowProcW(hwnd, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    root = GetAncestor(hwnd, GA_ROOT);
    RedrawWindow(root, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
    ui_echo_painted(WM_PAINT, hwnd, root);
    if (ui_panel.log)
        fprintf(stderr, "ui   command bar painted once, %lu ms after its first change (%s)\n",
                GetTickCount() - ui_panel.since, why);
}

static void CALLBACK ui_panel_late(HWND hwnd, UINT msg, UINT_PTR id, DWORD now) { ui_panel_release("time"); }

static void ui_panel_hold(BYTE *bar)
{
    HWND hwnd;
    char cls[16];

    if (!bar || !ui_panel_ours()) return;
    if (ui_panel.held && IsWindow(ui_panel.held)) return;
    hwnd = *(HWND *)(bar + UI_PANEL_HWND);
    if (!hwnd || !IsWindowVisible(hwnd) || GetWindowThreadProcessId(hwnd, NULL) != ui_idle.tid ||
        !GetClassNameA(hwnd, cls, sizeof(cls)) || strcmp(cls, "XTPTaskPanel"))
        return;
    /* without the timer nothing would be sure to end it */
    if (ui_panel.timer) KillTimer(NULL, ui_panel.timer);
    if (!(ui_panel.timer = SetTimer(NULL, 0, UI_PANEL_LATEST_MS, ui_panel_late))) return;
    ui_panel.held = hwnd;
    ui_panel.since = GetTickCount();
    ui_panel.holds++;
    DefWindowProcW(hwnd, WM_SETREDRAW, FALSE, 0);
}

static LONG WINAPI ui_panel_add_callback(BYTE *bar, void *event, void *data, HINSTANCE inst, UINT id, const WCHAR *caption,
                                         int a, int b, int c, int d, int e, int f)
{
    ui_panel_hold(bar);
    return ui_panel.add_callback(bar, event, data, inst, id, caption, a, b, c, d, e, f);
}

static LONG WINAPI ui_panel_add_window(BYTE *bar, void *wnd, int w, int h, HINSTANCE inst, UINT id, const WCHAR *caption,
                                       int a, int b, int c, int d, int e, int f)
{
    ui_panel_hold(bar);
    return ui_panel.add_window(bar, wnd, w, h, inst, id, caption, a, b, c, d, e, f);
}

static LONG WINAPI ui_panel_remove(BYTE *bar, int group, int layout)
{
    ui_panel_hold(bar);
    return ui_panel.remove(bar, group, layout);
}

/* The answer as it would be without WM_SETREDRAW. */
static BOOL WINAPI ui_panel_IsWindowVisible(HWND hwnd)
{
    HWND held = ui_panel.held, w = hwnd;

    if (!held || !ui_panel_ours() || (hwnd != held && !IsChild(held, hwnd))) return ui_panel.IsWindowVisible(hwnd);
    for (; w && w != held; w = GetAncestor(w, GA_PARENT))
        if (!(GetWindowLongPtrW(w, GWL_STYLE) & WS_VISIBLE)) return FALSE;
    return w && ui_panel.IsWindowVisible(GetAncestor(held, GA_PARENT));
}

/* After each message of the UI thread. The new height comes with a registered message to the window of the command bar. */
static void ui_panel_end(const MSG *msg)
{
    MSG next;
    char cls[32];

    if (!ui_panel.held || !msg || msg->message < 0xc000 || !ui_panel_ours()) return;
    if (!IsWindow(msg->hwnd) || !GetClassNameA(msg->hwnd, cls, sizeof(cls)) || strcmp(cls, "XTPDockingPaneMiniWnd")) return;
    if (!PeekMessageW(&next, msg->hwnd, 0xc000, 0xffff, PM_NOREMOVE)) ui_panel_release("resized");
}

/* The message loop is about to wait for a message. */
static void ui_panel_idle(void)
{
    MSG next;
    if (ui_panel.held && ui_panel_ours() && !PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE)) ui_panel_release("idle");
}

/* mod: partDcx.dll or partDcxdm.dll with its imports resolved */
static void ui_panel_patch(HMODULE mod)
{
    static const WCHAR *const asks[] = { L"control.dll", L"ToolkitPro2410vc170x64U.dll", L"cmdspt.dll", L"jengine.dll",
                                         L"mfc140u.dll" };
    HMODULE ctl = GetModuleHandleW(L"control.dll"), m;
    void *old;
    int i;

    if (!mod || !ctl || !ui_panel.on) return;
    ui_panel.add_callback = (ui_panel_add_callback_fn)(void *)GetProcAddress(ctl, UI_PANEL_ADD_CALLBACK);
    ui_panel.add_window = (ui_panel_add_window_fn)(void *)GetProcAddress(ctl, UI_PANEL_ADD_WINDOW);
    ui_panel.remove = (ui_panel_remove_fn)(void *)GetProcAddress(ctl, UI_PANEL_REMOVE);
    if (!ui_panel.add_callback || !ui_panel.add_window || !ui_panel.remove) return;
    if (!ui_panel.IsWindowVisible)
    {
        ui_panel.IsWindowVisible = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsWindowVisible");
        for (i = 0; i < (int)(sizeof(asks) / sizeof(asks[0])); i++)
        {
            m = GetModuleHandleW(asks[i]);
            old = m ? ui_patch_import(m, "user32.dll", "IsWindowVisible", (void *)ui_panel_IsWindowVisible) : NULL;
            if (old && old != (void *)ui_panel.IsWindowVisible) ui_patch_import(m, "user32.dll", "IsWindowVisible", old);
        }
    }
    ui_patch_import(mod, "user32.dll", "IsWindowVisible", (void *)ui_panel_IsWindowVisible);
    ui_patch_import(mod, "control.dll", UI_PANEL_ADD_CALLBACK, (void *)ui_panel_add_callback);
    ui_patch_import(mod, "control.dll", UI_PANEL_ADD_WINDOW, (void *)ui_panel_add_window);
    ui_patch_import(mod, "control.dll", UI_PANEL_REMOVE, (void *)ui_panel_remove);
}

#endif
