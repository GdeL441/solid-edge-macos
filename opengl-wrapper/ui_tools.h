/* Two reasons why Solid Edge's tools react later on a Mac than on Windows (docs/ui-idle.md):
 *  - Each command that highlights what is under the pointer restarts a timer at every mouse move and looks for the object
 *    when it fires: 15 ms in the Select tool and for reference planes, 30 ms in sketch and draft commands, 40 ms in the
 *    measure tool. A Mac reports moves about every 8 ms, so it never fires before the mouse stops. ui_tools_SetTimer lets a
 *    timer that is already running go on, and starts all of them with the 15 ms of the Select tool.
 *  - Before it shows the command bar, jengine.dll asks whether its window is on the screen. control.dll takes the part of
 *    the monitor outside the work area for the taskbar. With a menu bar and a Dock that part is not one rectangle, and
 *    SubtractRect returns the whole monitor: every window counts as hidden, and jengine.dll builds a new one for each
 *    group of buttons. */
#ifndef UI_TOOLS_H
#define UI_TOOLS_H

#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_TOOLS_SHORT_MS 60            /* longer ones wait on purpose until the mouse rests, 700 ms for QuickPick */
#define UI_TOOLS_FIRST_MS 15
#define UI_TOOLS_STALE_MS 200           /* a timer that did not fire for so long is gone, with its window perhaps */
#define UI_TOOLS_TIMERS 8
#define UI_ONSCREEN "?IsWindowRectOnScreen@@YA_NPEAUtagRECT@@_N@Z"

typedef struct
{
    HWND hwnd;
    UINT_PTR id;
    UINT ms;
    DWORD start;
    BOOL early;                         /* started with UI_TOOLS_FIRST_MS instead of ms */
    BOOL running;                       /* set by SetTimer, not fired or killed since */
    BOOL killed;                        /* KillTimer was asked for during the current mouse move and not carried out yet */
} ui_tools_timer;

static struct
{
    BOOL timers, onscreen, log;
    BOOL in_move;                       /* the UI thread is handling a WM_MOUSEMOVE */
    UINT_PTR (WINAPI *SetTimer)(HWND, UINT_PTR, UINT, TIMERPROC);
    BOOL (WINAPI *KillTimer)(HWND, UINT_PTR);
    bool (WINAPI *IsWindowRectOnScreen)(RECT *, bool);
    ui_tools_timer t[UI_TOOLS_TIMERS];
    LONG kept, corrected;
} ui_tools = { TRUE, TRUE };

static ui_tools_timer *ui_tools_find(HWND hwnd, UINT_PTR id)
{
    int i;
    for (i = 0; i < UI_TOOLS_TIMERS; i++)
        if (ui_tools.t[i].running && ui_tools.t[i].hwnd == hwnd && ui_tools.t[i].id == id) return &ui_tools.t[i];
    return NULL;
}

static BOOL ui_tools_ours(void)
{
    return ui_tools.timers && ui_idle.tid && GetCurrentThreadId() == ui_idle.tid;
}

static UINT_PTR WINAPI ui_tools_SetTimer(HWND hwnd, UINT_PTR id, UINT ms, TIMERPROC proc)
{
    ui_tools_timer *t;
    UINT_PTR ret;
    BOOL early;
    int i;

    if (!hwnd || !ui_tools_ours()) return ui_tools.SetTimer(hwnd, id, ms, proc);
    t = ui_tools_find(hwnd, id);
    if (t && ui_tools.in_move && !proc && t->ms == ms && GetTickCount() - t->start < UI_TOOLS_STALE_MS)
    {
        t->killed = FALSE;
        ui_tools.kept++;
        return id ? id : 1;
    }
    early = ui_tools.in_move && !proc && ms > UI_TOOLS_FIRST_MS && ms <= UI_TOOLS_SHORT_MS;
    ret = ui_tools.SetTimer(hwnd, id, early ? UI_TOOLS_FIRST_MS : ms, proc);
    if (t) t->running = FALSE;          /* replaced by the new one */
    if (ret && !proc && ms <= UI_TOOLS_SHORT_MS)
        for (i = 0; i < UI_TOOLS_TIMERS; i++)
            if (!ui_tools.t[i].running || GetTickCount() - ui_tools.t[i].start >= UI_TOOLS_STALE_MS)
            {
                ui_tools_timer n = { hwnd, id, ms, GetTickCount(), early, TRUE, FALSE };
                ui_tools.t[i] = n;
                break;
            }
    return ret;
}

static BOOL WINAPI ui_tools_KillTimer(HWND hwnd, UINT_PTR id)
{
    ui_tools_timer *t = hwnd && ui_tools_ours() ? ui_tools_find(hwnd, id) : NULL;

    if (t && ui_tools.in_move)
    {
        BOOL was = !t->killed;
        t->killed = TRUE;               /* a SetTimer in the same mouse move takes this back */
        return was;
    }
    if (t) t->running = FALSE;
    return ui_tools.KillTimer(hwnd, id);
}

static void ui_tools_flush(void)
{
    int i;
    for (i = 0; i < UI_TOOLS_TIMERS; i++)
        if (ui_tools.t[i].running && ui_tools.t[i].killed)
        {
            ui_tools.t[i].running = FALSE;
            ui_tools.KillTimer(ui_tools.t[i].hwnd, ui_tools.t[i].id);
        }
}

/* Around each message of the UI thread. Returns the state to hand to ui_tools_end. */
static BOOL ui_tools_begin(const MSG *msg)
{
    BOOL before = ui_tools.in_move;
    ui_tools_timer *t;

    if (!msg || !ui_tools.SetTimer || !ui_tools_ours()) return before;
    if (before) ui_tools_flush();       /* a message loop inside a mouse move */
    ui_tools.in_move = msg->message == WM_MOUSEMOVE;
    if (msg->message == WM_TIMER && (t = ui_tools_find(msg->hwnd, msg->wParam)))
    {
        t->running = FALSE;             /* fired: the next SetTimer starts it again */
        /* if the command lets it run on, then at its own pace */
        if (t->early) ui_tools.SetTimer(t->hwnd, t->id, t->ms, NULL);
    }
    return before;
}

static void ui_tools_end(BOOL before)
{
    if (!ui_tools.SetTimer || !ui_tools_ours()) return;
    if (ui_tools.in_move) ui_tools_flush();
    ui_tools.in_move = before;
}

/* Corrects a "no" for a window whose middle lies in the work area of a monitor. */
static bool WINAPI ui_tools_IsWindowRectOnScreen(RECT *rc, bool whole)
{
    bool ret = ui_tools.IsWindowRectOnScreen(rc, whole);
    MONITORINFO mi = { sizeof(mi) };
    HMONITOR mon;
    POINT mid;

    if (ret || whole || !rc) return ret;
    mid.x = rc->left + (rc->right - rc->left) / 2;
    mid.y = rc->top + (rc->bottom - rc->top) / 2;
    mon = MonitorFromPoint(mid, MONITOR_DEFAULTTONULL);
    if (!mon || !GetMonitorInfoW(mon, &mi) || !PtInRect(&mi.rcWork, mid)) return ret;
    ui_tools.corrected++;
    if (ui_tools.log)
        fprintf(stderr, "ui   on screen after all: %ld,%ld-%ld,%ld, monitor %ld,%ld-%ld,%ld, work area %ld,%ld-%ld,%ld\n",
                rc->left, rc->top, rc->right, rc->bottom, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right,
                mi.rcMonitor.bottom, mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom);
    return true;
}

/* Solid Edge's commands are in modules named *.dcx or *Dcx*.dll. Two others look for what is under the pointer as well:
 * AsmDvx.dll (assemblies) and CMDSPT2D.dll (drawings). name: without a terminating zero */
static BOOL ui_tools_has_commands(const WCHAR *name, int len)
{
    int i;
    if ((len == 10 && !_wcsnicmp(name, L"AsmDvx.dll", 10)) || (len == 12 && !_wcsnicmp(name, L"CMDSPT2D.dll", 12)))
        return TRUE;
    for (i = 0; i + 3 <= len; i++) if (!_wcsnicmp(name + i, L"dcx", 3)) return TRUE;
    return FALSE;
}

/* mod: a module with commands, its imports resolved */
static void ui_tools_patch_timers(HMODULE mod)
{
    HMODULE usr = GetModuleHandleW(L"user32.dll");

    if (!mod || !ui_tools.timers || !usr) return;
    ui_tools.KillTimer = (void *)GetProcAddress(usr, "KillTimer");
    ui_tools.SetTimer = (void *)GetProcAddress(usr, "SetTimer");
    /* KillTimer first: a timer is only kept running if its KillTimer is seen too */
    if (ui_patch_import(mod, "user32.dll", "KillTimer", (void *)ui_tools_KillTimer))
        ui_patch_import(mod, "user32.dll", "SetTimer", (void *)ui_tools_SetTimer);
}

/* mod: jengine.dll with its imports resolved */
static void ui_tools_patch_onscreen(HMODULE mod)
{
    HMODULE ctl = GetModuleHandleW(L"control.dll");

    if (!mod || !ctl || !ui_tools.onscreen) return;
    ui_tools.IsWindowRectOnScreen = (void *)GetProcAddress(ctl, UI_ONSCREEN);
    if (ui_tools.IsWindowRectOnScreen)
        ui_patch_import(mod, "control.dll", UI_ONSCREEN, (void *)ui_tools_IsWindowRectOnScreen);
}

#endif
