/* Checks the timeline log of ui_trace.h: which messages get a line, what it says, and that quick ones stay out.
 * Run it with tests/run-ui-idle-test.sh. */
#include "../ui_trace.h"
#include "../ui_trace_calls.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_APP) Sleep(20);
    if (m == WM_APP + 2) SendMessageW(h, WM_APP, 0, 0);
    if (m == WM_APP + 1)
    {
        HWND c;
        Sleep(20);
        c = CreateWindowW(L"plain", L"", WS_CHILD, 0, 0, 5, 5, h, NULL, NULL, NULL);
        ui_trace_window(EVENT_OBJECT_CREATE, c);
        ui_trace_present();
        ui_trace_present();
    }
    return DefWindowProcW(h, m, w, l);
}

static void run(HWND h, UINT m, WPARAM w)
{
    MSG msg = { h, m, w, 0, GetTickCount(), { 0, 0 } };
    ui_trace_begin(&msg);
    ui_calls_reset();
    DispatchMessageW(&msg);
    ui_calls_report();
    ui_trace_end(&msg);
}

static int count(const char *s)
{
    int n = 0;
    const char *p;
    for (p = ui_trace.buf; (p = strstr(p, s)); p++) n++;
    return n;
}

int main(void)
{
    WNDCLASSW wc = { 0 };
    HWND h;
    int i, n = 0;

    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"plain";
    RegisterClassW(&wc);
    h = CreateWindowW(L"plain", L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);

    run(h, WM_APP, 0);
    CHECK(!ui_trace.len);                                /* switched off */
    ui_trace.on = TRUE;
    ui_trace_init(GetCurrentThreadId());
    run(h, WM_NULL, 0);
    for (i = 0; i < 3; i++) run(h, WM_MOUSEMOVE, 0);
    CHECK(!ui_trace.len);
    run(h, WM_APP, 0);
    CHECK(count("msg 8000 plain took") == 1 && count("(3 quick moves before)") == 1);
    run(h, WM_KEYDOWN, 'A');
    CHECK(count("msg 0100") == 1 && !count("w="));       /* that a key was pressed, not which one */
    Sleep(15);
    run(h, WM_APP + 1, 0);
    CHECK(count("idle work took") == 1);
    CHECK(count("create plain") == 1 && count("presents 2 last at") == 1);
    CHECK(count(".exe+") >= 2);
    for (i = 0; i < 4; i++)
    {
        static void (*volatile p_run)(HWND, UINT, WPARAM) = run;
        p_run(h, WM_APP + 1, 0);
        if (i == 0) n = ui_trace.n_stacks;
    }
    CHECK(count("create plain") == 5 && ui_trace.n_stacks == n);   /* a stack is printed once per caller */
    CHECK(!count("calls ("));
    ui_calls_patch(GetModuleHandleW(NULL));
    run(h, WM_APP + 2, 0);
    CHECK(count("call SendMessageW 8000 plain") == 1);
    CHECK(!count("calls ("));                            /* 20 ms is too short for the summary */
    ui_calls_reset();
    { MSG m2 = { h, WM_APP + 2 }; ui_trace_begin(&m2); ui_calls_reset(); DispatchMessageW(&m2); DispatchMessageW(&m2);
      ui_calls_report(); ui_trace_end(&m2); }
    CHECK(count("calls (") == 1 && count("SendMessageW 2 ") == 1);
    {
        /* a key on its way through the main loop, handled before it is dispatched */
        MSG key = { h, WM_CHAR, '7', 0, GetTickCount(), { 0, 0 } };
        int calls = count("calls (");
        ui_trace_calls = ui_calls_loop;
        ui_trace_got(&key);
        SendMessageW(h, WM_APP, 0, 0);
        ui_trace_done(FALSE);
        CHECK(count("handled 0102 plain in ") == 1 && count("calls (") == calls + 1 && !count("all painted"));
        ui_trace_done(TRUE);
        CHECK(count("all painted") == 1 && count("handled") == 1);
        key.message = WM_TIMER;
        ui_trace_got(&key);
        ui_trace_done(TRUE);
        CHECK(count("handled") == 1 && count("all painted") == 1);   /* quick, and no key */
        ui_trace_gl("glA", NULL);
        ui_trace_present();
        ui_trace_gl("glA", main);
        Sleep(5);
        ui_trace_gl("glB", main);
        ui_trace_present();
        CHECK(count("drawing, 3 calls, longest: glA to glB ") == 1);
    }
    for (i = 0; i < 2000; i++) ui_trace_present();
    CHECK(ui_trace.len < (int)sizeof(ui_trace.buf));
    printf("ui_trace: %d failed\n", failures);
    return failures != 0;
}
