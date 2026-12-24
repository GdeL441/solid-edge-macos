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
#define UI_TRACE_GAPS      4
#define UI_TRACE_WORK_MS   15.0   /* work on a message outside its dispatch from here on gets a line */

static struct
{
    BOOL on;
    DWORD tid;
    LONGLONG freq, start;
    int depth;
    struct { LONGLONG t0; LONG presents; double last_present; } msg[UI_TRACE_DEPTH];
    LONGLONG idle_since, waited, last_event;
    LONG quiet_moves;
    LONGLONG got, key;                  /* when the main loop took its current message, the last key from the queue */
    long got_age;
    UINT got_msg;
    char got_cls[48];
    /* The last OpenGL call seen. Timed with the processor's counter: there are thousands in a frame, and in Wine each
     * QueryPerformanceCounter is a system call, which made the log itself cost milliseconds per frame. */
    struct { unsigned long long t, start; const char *name; double per_ms; } gl;
    struct { double ms; const char *from, *to; void *pc; } gap[UI_TRACE_GAPS];
    LONG gl_calls, gl_known;            /* known: queries answered without asking the driver */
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

static void (*ui_trace_calls)(BOOL start);  /* ui_trace_calls.h: count from here on, write what was counted */

static BOOL ui_trace_is_key(UINT m) { return m == WM_KEYDOWN || m == WM_KEYUP || m == WM_CHAR; }

/* The main loop took this message from the queue. Much of the work on a key happens before it is dispatched, if it is. */
static void ui_trace_got(const MSG *msg)
{
    if (!ui_trace_here() || ui_trace.depth) return;
    ui_trace.got = ui_trace_now();
    ui_trace.got_msg = msg->message;
    ui_trace.got_age = (long)(GetTickCount() - msg->time);
    ui_trace.got_cls[0] = 0;
    if (ui_trace_is_key(msg->message))
    {
        ui_trace.key = ui_trace.got;
        if (msg->hwnd) GetClassNameA(msg->hwnd, ui_trace.got_cls, sizeof(ui_trace.got_cls));
    }
    if (ui_trace_calls) ui_trace_calls(TRUE);
}

/* It is done with it. empty: and nothing else is waiting, so what the key changed has been painted. */
static void ui_trace_done(BOOL empty)
{
    LONGLONG now;
    double took;

    if (!ui_trace_here() || ui_trace.depth) return;
    if (ui_trace.got)
    {
        now = ui_trace_now();
        took = ui_trace_ms(now - ui_trace.got);
        if (ui_trace_is_key(ui_trace.got_msg) || took >= UI_TRACE_WORK_MS)
        {
            if (ui_trace_calls && took >= UI_TRACE_WORK_MS) ui_trace_calls(FALSE);
            ui_trace_line();
            ui_trace_text("handled %04x %s in %.1f age %ld\n", ui_trace.got_msg, ui_trace.got_cls, took, ui_trace.got_age);
        }
        ui_trace.got = 0;
    }
    if (empty && ui_trace.key)
    {
        ui_trace_line();
        ui_trace_text("all painted %.1f after the key was taken\n", ui_trace_ms(ui_trace_now() - ui_trace.key));
        ui_trace.key = 0;
    }
}

/* Between two presents: the longest stretches from one OpenGL call to the next. */
static void ui_trace_gl(const char *name, void *pc)
{
    unsigned long long now;
    double ms;
    int i, k;

    if (!ui_trace_here()) return;
    now = __rdtsc();
    ui_trace.gl_calls++;
    if (ui_trace.gl.t && ui_trace.gl.per_ms > 0 && (ms = (double)(now - ui_trace.gl.t) / ui_trace.gl.per_ms) >= 0.5)
        for (i = 0; i < UI_TRACE_GAPS; i++)
            if (ms > ui_trace.gap[i].ms)
            {
                for (k = UI_TRACE_GAPS - 1; k > i; k--) ui_trace.gap[k] = ui_trace.gap[k - 1];
                ui_trace.gap[i].ms = ms;
                ui_trace.gap[i].from = ui_trace.gl.name;
                ui_trace.gap[i].to = name;
                ui_trace.gap[i].pc = pc;
                break;
            }
    ui_trace.gl.t = now;
    ui_trace.gl.name = name;
}

static void ui_trace_gl_report(void)
{
    double since = ui_trace_ms(ui_trace_now() - ui_trace.start);
    int i;
    if (since > 10) ui_trace.gl.per_ms = (double)(__rdtsc() - ui_trace.gl.start) / since;
    if (ui_trace.gap[0].ms > 0)
    {
        ui_trace_line();
        ui_trace_text("  drawing, %ld calls, longest:", ui_trace.gl_calls);
        for (i = 0; i < UI_TRACE_GAPS && ui_trace.gap[i].ms > 0; i++)
        {
            char path[MAX_PATH] = "?";
            HMODULE mod = NULL;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (const WCHAR *)ui_trace.gap[i].pc, &mod) && mod)
                GetModuleFileNameA(mod, path, sizeof(path));
            ui_trace_text(" %s to %s %.1f (%.40s+%llx);", ui_trace.gap[i].from, ui_trace.gap[i].to, ui_trace.gap[i].ms,
                          strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path,
                          (unsigned long long)((BYTE *)ui_trace.gap[i].pc - (BYTE *)mod));
        }
        if (ui_trace.gl_known) ui_trace_text(" %ld queries answered from memory", ui_trace.gl_known);
        ui_trace_text("\n");
    }
    memset(ui_trace.gap, 0, sizeof(ui_trace.gap));
    ui_trace.gl_calls = ui_trace.gl_known = 0;
}

static void ui_trace_present(void)
{
    int d;
    if (!ui_trace_here()) return;
    ui_trace_gl("present", __builtin_return_address(0));
    ui_trace_gl_report();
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
    ui_trace.gl.start = __rdtsc();
    ui_trace.tid = tid;
}

#endif
