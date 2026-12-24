/* Window messages stay cheap while a sketch is open (docs/ui-idle.md).
 *
 * A sketch is an in-place active OLE object. For as long as it is open, ole32's OleSetMenuDescriptor keeps two message
 * hooks on the UI thread, which pass menu messages of the frame window on to the object. With a WH_CALLWNDPROC hook in
 * place Wine can no longer call a window procedure directly: every SendMessage takes four wineserver round trips (find
 * the hook, look for a property on the window, ask for the next hook, finish).
 *
 * ole32 only cares about four sent messages and one posted one, all of them for the frame window. So give it hook
 * handles that are not real, watch the frame window here and call the two hook procedures for just those messages. */
#ifndef UI_OLE_H
#define UI_OLE_H

#include <windows.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_OLE_GETMSG  ((HHOOK)(ULONG_PTR)0x5e01e001)
#define UI_OLE_CALLWND ((HHOOK)(ULONG_PTR)0x5e01e002)

static struct
{
    HHOOK (WINAPI *set)(int, HOOKPROC, HINSTANCE, DWORD);
    BOOL (WINAPI *unhook)(HHOOK);
    LRESULT (WINAPI *next)(HHOOK, int, WPARAM, LPARAM);
    BOOL off, log;
    BOOL on;                        /* ole32 is patched */
    HWND wanted;                    /* frame window of the OleSetMenuDescriptor call in progress */
    DWORD tid;                      /* thread that has the hooks, or is asking for them */
    HOOKPROC getmsg, callwnd;       /* the hook procedures while the hooks are "installed" */
    HWND frame;
    struct { HWND hwnd; WNDPROC prev; } sub[8];   /* frame windows watched so far */
    volatile LONG installs;
} ui_ole;

static LRESULT CALLBACK ui_ole_frame_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC prev = NULL;
    int i;

    for (i = 0; i < (int)ARRAYSIZE(ui_ole.sub); i++)
        if (ui_ole.sub[i].hwnd == hwnd) { prev = ui_ole.sub[i].prev; break; }
    if (!prev) return DefWindowProcW(hwnd, msg, wp, lp);
    if (ui_ole.callwnd && hwnd == ui_ole.frame &&
        (msg == WM_INITMENU || msg == WM_INITMENUPOPUP || msg == WM_MENUSELECT || msg == WM_DRAWITEM))
    {
        CWPSTRUCT cwp = { lp, wp, msg, hwnd };
        ui_ole.callwnd(HC_ACTION, 0, (LPARAM)&cwp);
    }
    if (msg == WM_NCDESTROY)
    {
        ui_ole.sub[i].hwnd = NULL;
        if ((WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == ui_ole_frame_proc)
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)prev);
    }
    return CallWindowProcW(prev, hwnd, msg, wp, lp);
}

/* Puts ui_ole_frame_proc in front of the frame window's procedure. It stays there until the window is destroyed. */
static BOOL ui_ole_watch(HWND frame)
{
    int i, slot = -1;
    WNDPROC prev;

    for (i = 0; i < (int)ARRAYSIZE(ui_ole.sub); i++)
    {
        if (ui_ole.sub[i].hwnd == frame) return TRUE;
        if (slot < 0 && !ui_ole.sub[i].hwnd) slot = i;
    }
    if (slot < 0 || !IsWindowUnicode(frame)) return FALSE;
    if (!(prev = (WNDPROC)GetWindowLongPtrW(frame, GWLP_WNDPROC))) return FALSE;
    ui_ole.sub[slot].prev = prev;
    ui_ole.sub[slot].hwnd = frame;
    if (SetWindowLongPtrW(frame, GWLP_WNDPROC, (LONG_PTR)ui_ole_frame_proc)) return TRUE;
    ui_ole.sub[slot].hwnd = NULL;
    return FALSE;
}

static HHOOK WINAPI ui_ole_SetWindowsHookExW(int id, HOOKPROC proc, HINSTANCE inst, DWORD tid)
{
    if (ui_ole.wanted && tid == ui_ole.tid && tid == GetCurrentThreadId())
    {
        if (id == WH_GETMESSAGE) { ui_ole.getmsg = proc; return UI_OLE_GETMSG; }
        if (id == WH_CALLWNDPROC)
        {
            ui_ole.frame = ui_ole.wanted;
            ui_ole.callwnd = proc;
            InterlockedIncrement(&ui_ole.installs);
            return UI_OLE_CALLWND;
        }
    }
    return ui_ole.set(id, proc, inst, tid);
}

static BOOL WINAPI ui_ole_UnhookWindowsHookEx(HHOOK hook)
{
    if (hook == UI_OLE_GETMSG) { ui_ole.getmsg = NULL; return TRUE; }
    if (hook == UI_OLE_CALLWND) { ui_ole.callwnd = NULL; ui_ole.frame = NULL; return TRUE; }
    return ui_ole.unhook(hook);
}

static LRESULT WINAPI ui_ole_CallNextHookEx(HHOOK hook, int code, WPARAM wp, LPARAM lp)
{
    if (hook == UI_OLE_GETMSG || hook == UI_OLE_CALLWND) return 0;   /* real hooks are called by Wine, not from here */
    return ui_ole.next(hook, code, wp, lp);
}

/* Around a call of OleSetMenuDescriptor(menu != NULL). Without a successful ui_ole_begin ole32 gets real hooks. */
static void ui_ole_begin(HWND frame)
{
    HMODULE ole = ui_ole.on || ui_ole.off ? NULL : GetModuleHandleW(L"ole32.dll");
    if (ole)
    {
        HMODULE usr = GetModuleHandleW(L"user32.dll");
        ui_ole.set = (void *)GetProcAddress(usr, "SetWindowsHookExW");
        ui_ole.unhook = (void *)GetProcAddress(usr, "UnhookWindowsHookEx");
        ui_ole.next = (void *)GetProcAddress(usr, "CallNextHookEx");
        /* SetWindowsHookExW last: without the other two nobody may see one of our handles */
        if (ui_ole.set && ui_ole.unhook && ui_ole.next &&
            ui_patch_import(ole, "user32.dll", "UnhookWindowsHookEx", (void *)ui_ole_UnhookWindowsHookEx) &&
            ui_patch_import(ole, "user32.dll", "CallNextHookEx", (void *)ui_ole_CallNextHookEx) &&
            ui_patch_import(ole, "user32.dll", "SetWindowsHookExW", (void *)ui_ole_SetWindowsHookExW))
            ui_ole.on = TRUE;
    }
    if (!ui_ole.on || ui_ole.callwnd || ui_ole.getmsg) return;   /* one thread at a time; others get real hooks */
    if (GetWindowThreadProcessId(frame, NULL) != GetCurrentThreadId() || !ui_ole_watch(frame)) return;
    ui_ole.tid = GetCurrentThreadId();
    ui_ole.wanted = frame;
    if (ui_ole.log) fprintf(stderr, "ui   sketch opened without message hooks\n");
}

static void ui_ole_end(void)
{
    if (ui_ole.tid == GetCurrentThreadId()) ui_ole.wanted = NULL;
}

/* The WH_GETMESSAGE half: a menu command for the frame may belong to the active object. Returns the message to
 * dispatch, either msg itself or the changed copy in *copy. */
static const MSG *ui_ole_dispatch(const MSG *msg, MSG *copy)
{
    if (!ui_ole.getmsg || !msg || msg->message != WM_COMMAND || msg->hwnd != ui_ole.frame || HIWORD(msg->wParam) ||
        ui_ole.tid != GetCurrentThreadId())
        return msg;
    *copy = *msg;
    ui_ole.getmsg(HC_ACTION, PM_REMOVE, (LPARAM)copy);
    return copy;
}

#endif
