/* Checks the timeline log of ui_trace.h: which messages get a line, what it says, and that quick ones stay out.
 * Run it with tests/run-ui-idle-test.sh. */
#include "../ui_trace.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_APP) Sleep(20);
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
    DispatchMessageW(&msg);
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
    for (i = 0; i < 2000; i++) ui_trace_present();
    CHECK(ui_trace.len < (int)sizeof(ui_trace.buf));
    printf("ui_trace: %d failed\n", failures);
    return failures != 0;
}
