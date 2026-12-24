/* Idle work of jengine.dll's message loop (docs/ui-idle.md). Included by memdc_gl.c and tests/ui_idle_test.c.
 *
 * After each message that is not a mouse move, jengine counts up from 0 while the queue stays empty: one PeekMessageW per
 * step, at 1000 a refresh of every toolbar button, at 10000 the end. Nothing else runs on the UI thread during a refresh,
 * so the hover highlight and the next click wait for it. On Windows a step costs about a microsecond and a refresh
 * hardly shows. In Wine each of these calls is a system call or a round trip to wineserver, and Gecko (the tooltips)
 * and WebView2 post messages to windows of their own on this thread, each of which starts it all over again.
 *
 *   MEMDC_GL_IDLE_PEEK   while the queue is empty, look at it at most every 0.2 ms
 *   MEMDC_GL_IDLE_WALK   get the windows of a refresh as one list instead of asking for each window's neighbour
 *   MEMDC_GL_IDLE_QUIET  messages between Gecko's or WebView2's own windows start no refresh, one follows when all is quiet
 */
#ifndef UI_IDLE_H
#define UI_IDLE_H

#include "ui_trace.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define UI_IDLE_WM_UPDATE 0x0363   /* MFC's WM_IDLEUPDATECMDUI */
#define UI_IDLE_NO_IDLE   0x0118   /* WM_SYSTIMER: jengine does no idle work after it */
#define UI_IDLE_QUIET_MS  250

/* exports of mfc140u.dll, which has no names for them */
#define UI_IDLE_ORD_DESCENDANTS 12782   /* CWnd::SendMessageToDescendants */
#define UI_IDLE_ORD_PERMANENT   4730    /* CWnd::FromHandlePermanent */
#define UI_IDLE_ORD_CALLPROC    2152    /* AfxCallWndProc */

typedef void (WINAPI *ui_idle_descendants_fn)(HWND, UINT, WPARAM, LPARAM, BOOL, BOOL);

struct ui_idle_list { HWND *hwnd; DWORD n, max; };

static struct
{
    BOOL peek, walk, quiet;                /* what is switched on */
    BYTE *mod;                             /* jengine.dll */
    DWORD size;
    DWORD tid;                             /* thread of the message loop; 0 until the main window exists */
    LONGLONG freq;

    BOOL (WINAPI *PeekMessageW)(LPMSG, HWND, UINT, UINT, UINT);
    BOOL (WINAPI *GetMessageW)(LPMSG, HWND, UINT, UINT);
    HWND (WINAPI *GetWindow)(HWND, UINT);
    ui_idle_descendants_fn descendants;
    void *(WINAPI *permanent)(HWND);
    LRESULT (WINAPI *callproc)(void *, HWND, UINT, WPARAM, LPARAM);

    const void *empty;                     /* caller whose last look found nothing */
    LONGLONG looked;
    DWORD owed;                            /* function with a message loop that skipped a refresh */

    DWORD fn;                              /* function that last asked for a refresh of a window's children */
    DWORD walk_fn;                         /* function that is going through the top-level windows */
    struct ui_idle_list top;
    DWORD top_at;

    volatile LONG skipped_peeks, updates, windows, quieted, late;
    volatile LONG64 update_time;
} ui_idle;

static void (*ui_idle_waiting)(void);   /* called when the message loop is about to wait */
static DWORD (*ui_idle_late_wait)(void);  /* ms until something is to be done if no message comes, or INFINITE */
static void (*ui_idle_late)(void);        /* does it */

static LONGLONG ui_idle_now(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

static BOOL ui_idle_ours(const void *caller)
{
    return ui_idle.mod && (SIZE_T)((const BYTE *)caller - ui_idle.mod) < ui_idle.size;
}

/* Start of the jengine function that contains this address, 0 if there is none. */
static DWORD ui_idle_function(const void *caller)
{
    ULONG64 base;
    RUNTIME_FUNCTION *rf = ui_idle_ours(caller) ? RtlLookupFunctionEntry((ULONG64)caller, &base, NULL) : NULL;
    return rf ? rf->BeginAddress : 0;
}

/* ---- looking at the queue ---- */
static BOOL WINAPI ui_idle_PeekMessageW(LPMSG msg, HWND hwnd, UINT lo, UINT hi, UINT flags)
{
    const void *caller = __builtin_return_address(0);
    BOOL ret;

    if (!ui_idle.peek || hwnd || lo || hi || flags != PM_NOREMOVE || GetCurrentThreadId() != ui_idle.tid)
        return ui_idle.PeekMessageW(msg, hwnd, lo, hi, flags);
    if (ui_idle.empty == caller && (ui_idle_now() - ui_idle.looked) * 5000 < ui_idle.freq)
    {
        InterlockedIncrement(&ui_idle.skipped_peeks);
        return FALSE;
    }
    ret = ui_idle.PeekMessageW(msg, hwnd, lo, hi, flags);
    if (ui_trace.on) ui_trace_done(!ret);
    ui_idle.empty = ret ? NULL : caller;
    ui_idle.looked = ui_idle_now();
    return ret;
}

/* ---- messages that change nothing in Solid Edge ---- */
static BOOL WINAPI ui_idle_GetMessageW(LPMSG msg, HWND hwnd, UINT lo, UINT hi)
{
    if (GetCurrentThreadId() == ui_idle.tid)
    {
        ui_idle.empty = NULL;
        if (ui_trace.on) ui_trace_done(FALSE);
        if (ui_idle_waiting) ui_idle_waiting();
        while (ui_idle_late && !hwnd && !lo && !hi)
        {
            MSG next;
            DWORD wait, got;
            LONGLONG since;
            if (ui_idle.PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE) || (wait = ui_idle_late_wait()) == INFINITE) break;
            since = ui_trace.on ? ui_trace_wait_begin() : 0;
            got = wait ? MsgWaitForMultipleObjectsEx(0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE) : WAIT_TIMEOUT;
            ui_trace_wait_end(since);
            if (got == WAIT_TIMEOUT) ui_idle_late();
        }
        while (ui_idle.owed && !hwnd && !lo && !hi && ui_idle_function(__builtin_return_address(0)) == ui_idle.owed)
        {
            MSG next;
            LONGLONG since = ui_trace.on ? ui_trace_wait_begin() : 0;
            DWORD got = MsgWaitForMultipleObjectsEx(0, NULL, UI_IDLE_QUIET_MS, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            ui_trace_wait_end(since);
            if (got == WAIT_TIMEOUT)
            {
                ui_idle.owed = 0;
                InterlockedIncrement(&ui_idle.late);
                memset(msg, 0, sizeof(*msg));   /* WM_NULL for no window: only starts the idle work */
                msg->time = GetTickCount();
                GetCursorPos(&msg->pt);
                return TRUE;
            }
            /* also answers messages sent by other threads, after which there may be nothing left */
            if (ui_idle.PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE)) break;
        }
    }
    if (ui_trace.on)
    {
        LONGLONG since = ui_trace_wait_begin();
        BOOL ret = ui_idle.GetMessageW(msg, hwnd, lo, hi);
        ui_trace_wait_end(since);
        if (ret && msg && ret != -1) ui_trace_got(msg);
        return ret;
    }
    return ui_idle.GetMessageW(msg, hwnd, lo, hi);
}

static BOOL (*ui_idle_hold)(void);        /* TRUE: put off all refreshes for now */

/* Before a message is dispatched: is it one that Gecko or WebView2 sends to itself? */
static BOOL ui_idle_internal(const MSG *msg, const void *caller)
{
    char cls[40];

    if (!ui_idle.quiet || !msg || !msg->hwnd || GetCurrentThreadId() != ui_idle.tid || !ui_idle_ours(caller)) return FALSE;
    if (ui_idle_hold && (msg->message >= WM_USER || msg->message == WM_PAINT || msg->message == WM_TIMER) && ui_idle_hold())
        return TRUE;
    if (msg->message < WM_USER || !GetClassNameA(msg->hwnd, cls, sizeof(cls))) return FALSE;
    return !strcmp(cls, "nsAppShell:EventWindowClass") || !strcmp(cls, "Chrome_MessageWindow") ||
           !strcmp(cls, "SEMacTrackpad");       /* ui_pad.h */
}

/* After it was dispatched: jengine looks at its own copy again to decide about the idle work. */
static void ui_idle_dispatched(MSG *msg, const void *caller)
{
    msg->message = UI_IDLE_NO_IDLE;
    ui_idle.owed = ui_idle_function(caller);
    InterlockedIncrement(&ui_idle.quieted);
}

/* ---- the refresh ---- */
static BOOL CALLBACK ui_idle_collect(HWND hwnd, LPARAM lp)
{
    struct ui_idle_list *l = (struct ui_idle_list *)lp;
    if (l->n == l->max)
    {
        DWORD max = l->max ? 2 * l->max : 512;
        HWND *p = realloc(l->hwnd, max * sizeof(*p));
        if (!p) { l->n = 0; l->max = 0; free(l->hwnd); l->hwnd = NULL; return FALSE; }
        l->hwnd = p;
        l->max = max;
    }
    l->hwnd[l->n++] = hwnd;
    return TRUE;
}

/* MFC asks for the first child and the next neighbour of each window, which are three round trips per window. */
static void WINAPI ui_idle_SendMessageToDescendants(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, BOOL deep, BOOL permanent)
{
    struct ui_idle_list l = { 0 };
    LONGLONG t0;
    DWORD i;

    if (msg != UI_IDLE_WM_UPDATE || !permanent || GetCurrentThreadId() != ui_idle.tid)
    {
        ui_idle.descendants(hwnd, msg, wp, lp, deep, permanent);
        return;
    }
    t0 = ui_idle_now();
    ui_idle.fn = ui_idle_function(__builtin_return_address(0));
    if (ui_idle.walk && deep && hwnd)
    {
        EnumChildWindows(hwnd, ui_idle_collect, (LPARAM)&l);
        for (i = 0; i < l.n; i++)
        {
            /* NULL for windows of others and for those that an earlier update has destroyed */
            void *wnd = ui_idle.permanent(l.hwnd[i]);
            if (wnd) ui_idle.callproc(wnd, l.hwnd[i], msg, wp, lp);
        }
        InterlockedExchangeAdd(&ui_idle.windows, (LONG)l.n);
    }
    if (!l.hwnd) ui_idle.descendants(hwnd, msg, wp, lp, deep, permanent);   /* no children, or no memory */
    free(l.hwnd);
    InterlockedIncrement(&ui_idle.updates);
    InterlockedExchangeAdd64(&ui_idle.update_time, ui_idle_now() - t0);
}

/* After the main window the refresh goes through all top-level windows of the desktop, but only does something for those
 * with a CWnd, and MFC knows these for the current thread only. So give it the windows of this thread. */
static HWND WINAPI ui_idle_GetWindow(HWND hwnd, UINT cmd)
{
    if (ui_idle.walk && GetCurrentThreadId() == ui_idle.tid)
    {
        if (cmd == GW_CHILD && ui_idle.fn && hwnd == GetDesktopWindow() &&
            ui_idle_function(__builtin_return_address(0)) == ui_idle.fn)
        {
            ui_idle.walk_fn = ui_idle.fn;
            ui_idle.fn = 0;
            ui_idle.top.n = 0;
            ui_idle.top_at = 0;
            EnumThreadWindows(ui_idle.tid, ui_idle_collect, (LPARAM)&ui_idle.top);
            if (ui_idle.top.n) return ui_idle.top.hwnd[0];
            ui_idle.walk_fn = 0;
        }
        else if (cmd == GW_HWNDNEXT && ui_idle.walk_fn && ui_idle.top_at < ui_idle.top.n &&
                 hwnd == ui_idle.top.hwnd[ui_idle.top_at] &&
                 ui_idle_function(__builtin_return_address(0)) == ui_idle.walk_fn)
        {
            while (++ui_idle.top_at < ui_idle.top.n)
                if (IsWindow(ui_idle.top.hwnd[ui_idle.top_at])) return ui_idle.top.hwnd[ui_idle.top_at];
            ui_idle.walk_fn = 0;
            return NULL;
        }
    }
    return ui_idle.GetWindow(hwnd, cmd);
}

/* Redirects mod's import dll!fn to repl. Returns the previous target, or NULL if mod does not import it. */
static void *ui_patch_import(HMODULE mod, const char *dll, const char *fn, void *repl)
{
    BYTE *b = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;

    if (!mod || ((IMAGE_DOS_HEADER *)b)->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return NULL;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), dll)) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            void *old = (void *)(ULONG_PTR)iat->u1.Function;
            DWORD prot;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name, fn)) continue;
            if (old == repl || !VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &prot)) return NULL;
            iat->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&iat->u1.Function, sizeof(void *), prot, &prot);
            return old;
        }
    }
    return NULL;
}

/* Redirects mod's import dll!#ordinal to repl. Returns the previous target, or NULL if mod does not import it. */
static void *ui_patch_import_ordinal(HMODULE mod, const char *dll, WORD ordinal, void *repl)
{
    BYTE *b = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp;

    if (!dd->VirtualAddress) return NULL;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), dll) || !imp->OriginalFirstThunk) continue;
        name = (IMAGE_THUNK_DATA *)(b + imp->OriginalFirstThunk);
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            void *old = (void *)(ULONG_PTR)iat->u1.Function;
            DWORD prot;
            if (!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) || IMAGE_ORDINAL(name->u1.Ordinal) != ordinal) continue;
            if (old == repl || !VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &prot)) return NULL;
            iat->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&iat->u1.Function, sizeof(void *), prot, &prot);
            return old;
        }
    }
    return NULL;
}

/* mod: jengine.dll with its imports resolved. Nothing changes until ui_idle.tid is set. */
static void ui_idle_patch(HMODULE mod)
{
    HMODULE usr = GetModuleHandleW(L"user32.dll"), mfc = GetModuleHandleW(L"mfc140u.dll");
    LARGE_INTEGER f;

    if (!mod || ui_idle.mod || !(ui_idle.peek || ui_idle.walk || ui_idle.quiet)) return;
    ui_idle.PeekMessageW = (void *)GetProcAddress(usr, "PeekMessageW");
    ui_idle.GetMessageW = (void *)GetProcAddress(usr, "GetMessageW");
    ui_idle.GetWindow = (void *)GetProcAddress(usr, "GetWindow");
    if (mfc)
    {
        ui_idle.descendants = (void *)GetProcAddress(mfc, MAKEINTRESOURCEA(UI_IDLE_ORD_DESCENDANTS));
        ui_idle.permanent = (void *)GetProcAddress(mfc, MAKEINTRESOURCEA(UI_IDLE_ORD_PERMANENT));
        ui_idle.callproc = (void *)GetProcAddress(mfc, MAKEINTRESOURCEA(UI_IDLE_ORD_CALLPROC));
    }
    if (!ui_idle.permanent || !ui_idle.callproc) ui_idle.walk = FALSE;
    if (!QueryPerformanceFrequency(&f)) return;
    ui_idle.freq = f.QuadPart;
    ui_idle.size = ((IMAGE_NT_HEADERS *)((BYTE *)mod + ((IMAGE_DOS_HEADER *)mod)->e_lfanew))->OptionalHeader.SizeOfImage;
    ui_idle.mod = (BYTE *)mod;
    /* without the second one a refresh that was put off would never come */
    if (!ui_patch_import(mod, "user32.dll", "GetMessageW", (void *)ui_idle_GetMessageW)) ui_idle.quiet = ui_idle.peek = FALSE;
    if (ui_idle.peek) ui_patch_import(mod, "user32.dll", "PeekMessageW", (void *)ui_idle_PeekMessageW);
    if (ui_idle.descendants &&
        ui_patch_import_ordinal(mod, "mfc140u.dll", UI_IDLE_ORD_DESCENDANTS, (void *)ui_idle_SendMessageToDescendants) &&
        ui_idle.walk)
        ui_patch_import(mod, "user32.dll", "GetWindow", (void *)ui_idle_GetWindow);
}

#endif
