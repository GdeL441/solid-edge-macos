/* Shows the last thing that was painted (docs/ui-idle.md). Included by memdc_gl.c and tests/ui_echo_test.c.
 *
 * winemac.drv copies a window's pixels to one of two buffers in turn and hands that one to its layer. Two such flushes
 * within one refresh of the screen hand over the buffer that is on the screen already, so macOS sees no change and the
 * window keeps its old picture until the next flush. A typed digit makes two or three: EndPaint flushes, and so does the
 * end of the message queue after the caret was drawn.
 *
 * So once a window has been quiet for UI_ECHO_MS, a thread of its own copies one pixel of it onto itself and looks at its
 * empty message queue, which flushes the window once more, apart from the others. The UI thread does nothing for it. */
#ifndef UI_ECHO_H
#define UI_ECHO_H

#include <windows.h>
#include <stdio.h>

#define UI_ECHO_MS      20
#define UI_ECHO_MAX_MS  60      /* while painting goes on, show it this often */
#define UI_ECHO_WINDOWS 4

static struct
{
    BOOL on, log;
    BOOL ready, failed;
    SRWLOCK lock;
    HANDLE wake;
    HWND root[UI_ECHO_WINDOWS], hwnd[UI_ECHO_WINDOWS];
    int n;
    DWORD first, last;          /* when the oldest and the newest of them painted */
    volatile LONG echoes;
} ui_echo = { TRUE };

/* The pixel must be one that shows, or the window does not count as changed. */
static BOOL ui_echo_touch(HWND hwnd)
{
    RECT rc;
    POINT p[5];
    HDC dc;
    int i;
    BOOL done = FALSE;

    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || !(dc = GetDCEx(hwnd, NULL, DCX_CACHE))) return FALSE;
    if (GetClipBox(dc, &rc) > NULLREGION)
    {
        p[0].x = p[2].x = rc.left; p[1].x = p[3].x = rc.right - 1; p[4].x = (rc.left + rc.right) / 2;
        p[0].y = p[1].y = rc.top; p[2].y = p[3].y = rc.bottom - 1; p[4].y = (rc.top + rc.bottom) / 2;
        for (i = 0; i < 5 && !done; i++)
            if (PtVisible(dc, p[i].x, p[i].y)) done = BitBlt(dc, p[i].x, p[i].y, 1, 1, dc, p[i].x, p[i].y, SRCCOPY);
    }
    ReleaseDC(hwnd, dc);
    return done;
}

static DWORD WINAPI ui_echo_thread(void *arg)
{
    for (;;)
    {
        HWND hwnd[UI_ECHO_WINDOWS];
        int i, n = 0, touched = 0;
        MSG msg;

        WaitForSingleObject(ui_echo.wake, INFINITE);
        while (!n)
        {
            DWORD now, wait = 0;
            AcquireSRWLockExclusive(&ui_echo.lock);
            now = GetTickCount();
            if (!ui_echo.n) { ReleaseSRWLockExclusive(&ui_echo.lock); break; }
            if (now - ui_echo.last < UI_ECHO_MS && now - ui_echo.first < UI_ECHO_MAX_MS)
                wait = UI_ECHO_MS - (now - ui_echo.last);
            else
            {
                n = ui_echo.n;
                memcpy(hwnd, ui_echo.hwnd, sizeof(hwnd));
                ui_echo.n = 0;
            }
            ReleaseSRWLockExclusive(&ui_echo.lock);
            if (wait) Sleep(wait);
        }
        for (i = 0; i < n; i++) touched += ui_echo_touch(hwnd[i]);
        if (!touched) continue;
        PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
        if (InterlockedIncrement(&ui_echo.echoes) == 1 && ui_echo.log)
            fprintf(stderr, "ui   what was painted is shown once more after %d ms\n", UI_ECHO_MS);
    }
    return 0;
}

/* Messages after which a window may look different. Mouse moves are left out: what they change comes as a WM_PAINT. */
static BOOL ui_echo_paints(UINT msg)
{
    return msg == WM_PAINT || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
           msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONUP;
}

/* After a message was dispatched. root: the top-level window the message was for, asked for before, as it may be gone. */
static void ui_echo_painted(UINT msg, HWND hwnd, HWND root)
{
    int i;

    if (!ui_echo.on || ui_echo.failed || !root || !ui_echo_paints(msg)) return;
    if (!ui_echo.ready)
    {
        HANDLE t = NULL;
        if ((ui_echo.wake = CreateEventW(NULL, FALSE, FALSE, NULL))) t = CreateThread(NULL, 0, ui_echo_thread, NULL, 0, NULL);
        if (!t) { ui_echo.failed = TRUE; return; }
        CloseHandle(t);
        ui_echo.ready = TRUE;
    }
    if (!IsWindow(hwnd)) hwnd = root;
    AcquireSRWLockExclusive(&ui_echo.lock);
    ui_echo.last = GetTickCount();
    if (!ui_echo.n) ui_echo.first = ui_echo.last;
    for (i = 0; i < ui_echo.n && ui_echo.root[i] != root; i++) ;
    if (i < UI_ECHO_WINDOWS)
    {
        ui_echo.root[i] = root;
        ui_echo.hwnd[i] = hwnd;
        if (i == ui_echo.n) ui_echo.n++;
    }
    ReleaseSRWLockExclusive(&ui_echo.lock);
    SetEvent(ui_echo.wake);
}

#endif
