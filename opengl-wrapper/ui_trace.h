/* MEMDC_GL_TRACE_UI=1 (off by default): a timeline of the UI thread in logs/start.log (docs/ui-idle.md).
 * Included by memdc_gl.c and tests/ui_trace_test.c.
 *
 * One line for each message that took long or put a picture on the screen, for each window created or shown meanwhile, and
 * for idle work between messages. "@7" is a call stack, printed in full the first time it occurs. The thread walks its own
 * stack where it already is in the wrapper, so nothing is ever suspended. Lines are written while the thread waits.
 */
#ifndef UI_TRACE_H
#define UI_TRACE_H

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define UI_TRACE_LONG_MS   5.0    /* messages and idle work from here on get a line */
#define UI_TRACE_GAP_MS    8.0    /* a window event after this long without another gets a call stack */
#define UI_TRACE_FRAMES    60
#define UI_TRACE_STACKS    512
#define UI_TRACE_DEPTH     8

static struct
{
    BOOL on;
    DWORD tid;
    LONGLONG freq, start;
    int depth;
    struct { LONGLONG t0; LONG presents; double last_present; } msg[UI_TRACE_DEPTH];
    LONGLONG idle_since, waited, last_event;
    LONG quiet_moves;
    DWORD stacks[UI_TRACE_STACKS];
    int n_stacks;
    char buf[1 << 16];
    int len;
} ui_trace;

static LONGLONG ui_trace_now(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

static double ui_trace_ms(LONGLONG d) { return (double)d * 1000.0 / (double)ui_trace.freq; }

static BOOL ui_trace_here(void) { return ui_trace.on && ui_trace.tid == GetCurrentThreadId(); }

static void ui_trace_flush(void)
{
    if (!ui_trace.len) return;
    fwrite(ui_trace.buf, 1, ui_trace.len, stderr);
    fflush(stderr);
    ui_trace.len = 0;
}

static void ui_trace_text(const char *fmt, ...)
{
    int room = (int)sizeof(ui_trace.buf) - ui_trace.len, n;
    va_list ap;
    if (room < 2048) { ui_trace_flush(); room = (int)sizeof(ui_trace.buf); }
    va_start(ap, fmt);
    n = vsnprintf(ui_trace.buf + ui_trace.len, room, fmt, ap);
    va_end(ap);
    if (n > 0) ui_trace.len += n < room ? n : room - 1;
}

static void ui_trace_line(void) { ui_trace_text("ui %10.1f ", ui_trace_ms(ui_trace_now() - ui_trace.start)); }

/* Ends the current line with this call stack: its number, and the frames if it is new. */
static void ui_trace_stack(void)
{
    void *pc[UI_TRACE_FRAMES];
    DWORD hash = 0;
    USHORT n = RtlCaptureStackBackTrace(1, UI_TRACE_FRAMES, pc, &hash);
    int i;

    for (i = 0; i < ui_trace.n_stacks; i++) if (ui_trace.stacks[i] == hash) break;
    ui_trace_text(" @%d", i);
    if (i == ui_trace.n_stacks && i < UI_TRACE_STACKS)
    {
        USHORT k;
        ui_trace.stacks[ui_trace.n_stacks++] = hash;
        for (k = 0; k < n; k++)
        {
            char path[MAX_PATH] = "?";
            const char *name;
            HMODULE mod = NULL;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (const WCHAR *)pc[k], &mod))
                GetModuleFileNameA(mod, path, sizeof(path));
            if (!mod) continue;
            name = strrchr(path, '\\');
            name = name ? name + 1 : path;
            if (!_strnicmp(name, "user32", 6) || !_strnicmp(name, "win32u", 6) || !_strnicmp(name, "ntdll", 5)) continue;
            ui_trace_text(" %.40s+%llx", name, (unsigned long long)((BYTE *)pc[k] - (BYTE *)mod));
        }
    }
    ui_trace_text("\n");
}

static void ui_trace_begin(const MSG *msg)
{
    LONGLONG now;
    if (!ui_trace_here() || !msg) return;
    now = ui_trace_now();
    if (!ui_trace.depth && ui_trace.idle_since)
    {
        double idle = ui_trace_ms(now - ui_trace.idle_since - ui_trace.waited);
        if (idle >= UI_TRACE_LONG_MS) { ui_trace_line(); ui_trace_text("idle work took %.1f\n", idle); }
    }
    if (ui_trace.depth < UI_TRACE_DEPTH)
    {
        ui_trace.msg[ui_trace.depth].t0 = now;
        ui_trace.msg[ui_trace.depth].presents = 0;
        ui_trace.msg[ui_trace.depth].last_present = 0;
    }
    ui_trace.depth++;
    ui_trace.last_event = now;
}

static BOOL (*ui_trace_in_box)(HWND);       /* a window in a box over the 3D view */

/* msg: as it was dispatched. Its window may be gone. */
static void ui_trace_end(const MSG *msg)
{
    double took;
    long age;
    int d;
    BOOL input;
    char cls[48] = "";

    if (!ui_trace_here() || !msg || !ui_trace.depth) return;
    d = --ui_trace.depth;
    if (!d) { ui_trace.idle_since = ui_trace_now(); ui_trace.waited = 0; }
    if (d >= UI_TRACE_DEPTH) return;
    took = ui_trace_ms(ui_trace_now() - ui_trace.msg[d].t0);
    input = (msg->message > WM_MOUSEMOVE && msg->message <= WM_MOUSELAST) ||
            msg->message == WM_KEYDOWN || msg->message == WM_KEYUP || msg->message == WM_CHAR ||
            (msg->message == WM_PAINT && msg->hwnd && ui_trace_in_box && ui_trace_in_box(msg->hwnd));
    if (took < UI_TRACE_LONG_MS && !ui_trace.msg[d].presents && !input)
    {
        if (msg->message == WM_MOUSEMOVE) ui_trace.quiet_moves++;
        return;
    }
    if (msg->hwnd) GetClassNameA(msg->hwnd, cls, sizeof(cls));
    ui_trace_line();
    if (d) ui_trace_text("(inside %d) ", d);
    /* age: how long the message waited in the queue. No key code: what is typed stays out of the log. */
    ui_trace_text("msg %04x", msg->message);
    if (msg->message == WM_TIMER || msg->message == WM_COMMAND) ui_trace_text(" w=%llx", (unsigned long long)msg->wParam);
    age = (long)(GetTickCount() - msg->time) - (long)took;
    ui_trace_text(" %s took %.1f age %ld", cls[0] ? cls : "(no window)", took, age > 0 ? age : 0);
    if (ui_trace.msg[d].presents)
        ui_trace_text(" presents %ld last at +%.1f", ui_trace.msg[d].presents, ui_trace.msg[d].last_present);
    if (ui_trace.quiet_moves) ui_trace_text(" (%ld quick moves before)", ui_trace.quiet_moves);
    ui_trace.quiet_moves = 0;
    ui_trace_text("\n");
}

/* Around GetMessageW of the main loop: this time is no work, and the moment to write. */
static LONGLONG ui_trace_wait_begin(void)
{
    if (!ui_trace_here() || ui_trace.depth) return 0;
    if (ui_trace.len > 4096 || ui_trace_ms(ui_trace_now() - ui_trace.idle_since) > 100) ui_trace_flush();
    return ui_trace_now();
}

static void ui_trace_wait_end(LONGLONG since)
{
    if (since) ui_trace.waited += ui_trace_now() - since;
}

static void ui_trace_present(void)
{
    int d;
    if (!ui_trace_here()) return;
    if (ui_trace.depth && ui_trace.depth <= UI_TRACE_DEPTH)
    {
        d = ui_trace.depth - 1;
        ui_trace.msg[d].presents++;
        ui_trace.msg[d].last_present = ui_trace_ms(ui_trace_now() - ui_trace.msg[d].t0);
    }
    ui_trace_line();
    ui_trace_text("present");
    if (!ui_trace.depth) ui_trace_text(" between messages");
    ui_trace_stack();
}

static void ui_trace_window(DWORD event, HWND hwnd)
{
    LONGLONG now;
    double gap;
    char cls[48] = "";
    const char *what = event == EVENT_OBJECT_CREATE ? "create" : event == EVENT_OBJECT_SHOW ? "show" :
                       event == EVENT_OBJECT_DESTROY ? "destroy" : event == EVENT_OBJECT_HIDE ? "hide" : NULL;

    if (!ui_trace_here() || !what) return;
    now = ui_trace_now();
    gap = ui_trace_ms(now - ui_trace.last_event);
    ui_trace.last_event = now;
    if (gap < UI_TRACE_GAP_MS && ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) || event != EVENT_OBJECT_SHOW)) return;
    GetClassNameA(hwnd, cls, sizeof(cls));
    ui_trace_line();
    ui_trace_text("%s %s, %.1f after the one before", what, cls, gap);
    ui_trace_stack();
}

/* a child window of the 3D view: each time it shows, hides, moves or changes its size */
static void ui_trace_box(DWORD event, HWND hwnd)
{
    char cls[48] = "";
    RECT rc = { 0 };

    if (!ui_trace_here() || (event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_HIDE &&
                             event != EVENT_OBJECT_LOCATIONCHANGE)) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE && !IsWindowVisible(hwnd)) return;
    GetClassNameA(hwnd, cls, sizeof(cls));
    GetWindowRect(hwnd, &rc);
    ui_trace_line();
    ui_trace_text("box %s %s %ldx%ld at %ld,%ld\n", event == EVENT_OBJECT_SHOW ? "shown" : event == EVENT_OBJECT_HIDE ?
                  "hidden" : "placed", cls, rc.right - rc.left, rc.bottom - rc.top, rc.left, rc.top);
}

static void ui_trace_init(DWORD tid)
{
    LARGE_INTEGER f;
    if (!ui_trace.on || ui_trace.tid || !tid || !QueryPerformanceFrequency(&f)) return;
    ui_trace.freq = f.QuadPart;
    ui_trace.start = ui_trace.last_event = ui_trace_now();
    ui_trace.tid = tid;
}

#endif
