/* Test of the trackpad gestures (ui_pad.h, ui_pad_mac.c) without macOS events and without Solid Edge.
 *   ui_pad_test.exe [<winemac.so> [<sheetvw.dvx>]]
 * The macOS functions are replaced by the ones below; a second thread plays the main thread of macOS and hands in events. With
 * winemac.so as argument the lookup of its variables is tested on the file too.
 */
#include <stdio.h>
#include "../ui_pad.h"

static int failed;
static void check(const char *what, BOOL ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed = 1;
}

/* ---- macOS ---- */
struct event
{
    uint64_t type, phase, momentum, precise, flags, buttons;
    double dx, dy, mag, time;
    struct ui_pad_pair at;
    int fingers, resting;
    struct ui_pad_pair touch[5];
};
static struct event *current;
static double event_clock;                 /* what the clock of the events is behind by */
static volatile LONG count, original, touch_views;
static struct { uint64_t rax; struct ui_pad_pair xmm; } result;
static void *(UI_UNIX *replaced)(void *, void *, void *);

/* These run without a Windows stack or as macOS code, so: no calls to Windows. */
static UI_UNIX void *mac_same(const char *s) { return (void *)s; }
static UI_UNIX void *mac_method(void *cls, void *sel) { return sel; }
static UI_UNIX BYTE mac_handle(void *self, void *cmd, void *event) { original++; return 0; }
static UI_UNIX void *mac_implementation(void *m) { return (void *)mac_handle; }
static UI_UNIX void *mac_replace(void *m, void *f) { replaced = f; return (void *)mac_handle; }
static UI_UNIX void *mac_create(intptr_t n) { return (void *)&count; }
static UI_UNIX intptr_t mac_signal(void *s) { __sync_fetch_and_add(&count, 1); return 0; }
static UI_UNIX intptr_t mac_wait(void *s, uint64_t t)
{
    for (;;)
    {
        LONG n = count;
        if (n > 0 && __sync_bool_compare_and_swap(&count, n, n - 1)) return 0;
        __builtin_ia32_pause();
    }
}
static UI_UNIX struct ui_pad_pair mac_location(void *e) { return ((struct event *)e)->at; }
static UI_UNIX int mac_usleep(unsigned int us)
{
    uint64_t end = __builtin_ia32_rdtsc() + us * 3000ull;
    while (__builtin_ia32_rdtsc() < end) __builtin_ia32_pause();
    return 0;
}

static UI_UNIX __attribute__((used)) void mac_answer(char *self, void *sel, uint64_t arg)
{
    struct event *e = current;
    int s;
    for (s = 0; s < S_LAST && ui_pad.sel[s] != sel; s++) ;
    result.rax = 0;
    switch (s)
    {
    case S_TYPE: result.rax = e->type; break;
    case S_PHASE: result.rax = e->phase; break;
    case S_MOMENTUM: result.rax = e->momentum; break;
    case S_PRECISE: result.rax = e->precise | 0xabcdef00; break;      /* a BOOL: only the low byte counts */
    case S_FLAGS: result.rax = e->flags; break;
    case S_BUTTONS: result.rax = e->buttons; break;
    case S_CGEVENT: result.rax = (uint64_t)e; break;
    case S_DX: result.xmm.x = e->dx; break;
    case S_DY: result.xmm.x = e->dy; break;
    case S_MAG: result.xmm.x = e->mag; break;
    case S_TIME: result.xmm.x = e->time; break;
    case S_MOVE_X: result.xmm.x = e->dx; break;
    case S_MOVE_Y: result.xmm.x = e->dy; break;
    case S_WINDOW: case S_CONTENT: result.rax = 1; break;
    case S_SETTOUCH: touch_views += arg == 2; break;
    case S_TOUCHES: result.rax = arg == 7 ? 100 : 0; break;
    case S_ALL: result.rax = 200; break;
    case S_COUNT: result.rax = self == (char *)200 ? e->fingers : self == (char *)400 ? 1 : 0; break;
    case S_AT: result.rax = 300 + arg; break;
    case S_RESTING: result.rax = self - (char *)300 >= e->fingers - e->resting; break;
    case S_NORM: result.xmm = e->touch[self - (char *)300]; break;
    case S_DEVICE: result.xmm.x = 400; result.xmm.y = 300; break;
    }
}
/* objc_msgSend answers in a different register for each kind of result */
void mac_send(void);
__asm__(".globl mac_send\nmac_send:\n  subq $8, %rsp\n  call mac_answer\n  movq mac_result(%rip), %rax\n  movq (%rax), %rax\n"
        "  movq mac_result(%rip), %rcx\n  movsd 8(%rcx), %xmm0\n  movsd 16(%rcx), %xmm1\n  addq $8, %rsp\n  ret\n");
void *mac_result = &result;

/* the library for the trackpad */
static int (UI_UNIX *contacts)(void *, void *, int, double, int);
static volatile LONG watched;
static UI_UNIX void *mac_variable(void *cls, const char *name) { return (void *)16; }
static UI_UNIX intptr_t mac_offset(void *var) { return (intptr_t)var; }
static UI_UNIX void *mac_open(const char *path, int how) { return (void *)500; }
static UI_UNIX void *mac_devices(void) { return (void *)400; }
static UI_UNIX void mac_reports(void *device, void *f) { contacts = f; }
static UI_UNIX void mac_start(void *device, int how) { watched++; }

static volatile double mac_time;                /* what the clock of macOS says */
static void mac_tick(void) { mac_time = ui_pad_now() - event_clock; }
static UI_UNIX uint64_t mac_clock(int which) { return which == 8 ? (uint64_t)(mac_time * 1e9) : 0; }
/* a report of the trackpad: the state of each contact, 4 touches, 6 has just been lifted */
static void touch_report(const char *states)
{
    static BYTE all[16][96];
    int n = 0;
    mac_tick();
    for (; states[n]; n++) *(int *)(all[n] + 20) = states[n] - '0';
    contacts(NULL, all, n, 0, 0);
}

static UI_UNIX void *mac_dlsym(void *lib, const char *name)
{
    static void *const fn[UI_PAD_NAMES] = { (void *)mac_same, (void *)mac_same, (void *)mac_method, (void *)mac_implementation,
        (void *)mac_replace, (void *)mac_send, (void *)mac_create, (void *)mac_signal, (void *)mac_wait, (void *)mac_location,
        (void *)mac_usleep, (void *)mac_variable, (void *)mac_offset, (void *)mac_open, (void *)mac_clock };
    static int n;
    if (lib == (void *)500) return name[2] == 'D' && name[8] == 'C' ? (void *)mac_devices : name[2] == 'R' ? (void *)mac_reports :
                                   (void *)mac_start;
    return n < UI_PAD_NAMES && lib == (void *)-2 ? fn[n++] : NULL;
}

/* ---- Solid Edge ---- */
struct camera { double zoom; int x, y; BYTE rest[UI_PAD_CAMERA - 16]; };
static struct camera camera;
static int wheels, plain, orients, downs, ups, moves, down_x, down_y, up_x, up_y, away;
static POINT zoom_at;

static double frame_ms;                     /* how long the view takes to draw */
static void wait_until(double t) { while (ui_pad_now() < t) ; }

static LONG WINAPI visual_can(HWND h, UINT m, WPARAM w, LPARAM l, DWORD f)
{ return m == WM_MOUSEWHEEL || (m >= WM_MOUSEFIRST && m <= WM_MBUTTONUP) ? S_OK : E_NOTIMPL; }
static LONG WINAPI visual_proc(HWND h, UINT m, WPARAM w, LPARAM l, DWORD f, void *ctx, void *cam, int *a, int *b, int *c, int *d)
{
    struct camera *k = cam;
    if (m == WM_MOUSEWHEEL && frame_ms) wait_until(ui_pad_now() + frame_ms / 1000);
    if (m == WM_MOUSEWHEEL) { k->zoom *= 1.2; k->rest[5]++; wheels++; plain += !ui_pad.moving; *a = 1; }
    if (m == WM_MBUTTONDOWN) { downs++; down_x = (short)LOWORD(l); down_y = (short)HIWORD(l); }
    if (m == WM_MBUTTONUP) { ups++; up_x = (short)LOWORD(l); up_y = (short)HIWORD(l); }
    if (m == WM_MOUSEMOVE) { moves++; away += !(w & MK_MBUTTON); }
    return S_OK;
}
static LONG WINAPI visual_zoom(void *cam, double by, const POINT *at) { ((struct camera *)cam)->zoom *= by; zoom_at = *at; return 0; }
static struct { double time; int x; } steps[1000];
static int nsteps;
static LONG WINAPI visual_orient(void *cam, int type, const POINT *a, const POINT *b, const POINT *c)
{
    ((struct camera *)cam)->x += c->x - b->x;
    ((struct camera *)cam)->y += c->y - b->y;
    orients += type == 4;
    if (nsteps < 1000) { steps[nsteps].x = c->x - b->x; steps[nsteps++].time = ui_pad_now(); }
    return 0;
}

static LRESULT CALLBACK view_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    int a = 0, b = 0, c = 0, d = 0;
    if (m == WM_NCHITTEST) return HTCLIENT;
    if (m < WM_MOUSEFIRST || m > WM_MOUSELAST) return DefWindowProcW(h, m, w, l);      /* Solid Edge asks later than that */
    if (ui_pad_view_can(h, m, w, l, 0) != S_OK) return DefWindowProcW(h, m, w, l);
    ui_pad_view_proc(h, m, w, l, 0, NULL, &camera, &a, &b, &c, &d);
    return 0;
}

/* The sheet of a draft, as JSheetView does it */
static double sheet_level = 100;
static POINT sheet_pan, sheet_at;
static int sheet_plain;
static LONG WINAPI manip_level(void *m, double *l) { *l = sheet_level; return S_OK; }
static LONG WINAPI manip_pan(void *m, int x, int y) { sheet_pan.x += x; sheet_pan.y += y; return S_OK; }
static double sheet_least, sheet_x, sheet_y;            /* where the corner of the sheet is, in pixels */
static LONG WINAPI manip_zoom(void *m, double l, POINT at)
{
    l = max(l, sheet_least);
    sheet_x = at.x + (sheet_x - at.x) * l / sheet_level;
    sheet_y = at.y + (sheet_y - at.y) * l / sheet_level;
    sheet_level = l;
    sheet_at = at;
    sheet_plain += !ui_pad.moving;
    return S_OK;
}
static LRESULT CALLBACK sheet_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_MOUSEWHEEL)
    {
        POINT at = { 1, 2 };
        double level;
        manip_level(NULL, &level);
        ui_pad_sheet_zoom(NULL, level * ((short)HIWORD(w) > 0 ? 1.25 : 0.8), at);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void sheet_module(const char *path)
{
    BYTE *b = (BYTE *)LoadLibraryExA(path, NULL, DONT_RESOLVE_DLL_REFERENCES);
    ui_pad_patch_sheet((HMODULE)b);
    check("sheetvw.dvx: Pan, Zoom and GetZoomLevel are found", ui_pad_sheet.level && ui_pad_sheet.pan && ui_pad_sheet.zoom);
    printf("      (%x, %x, %x)\n", (int)((BYTE *)ui_pad_sheet.level - b), (int)((BYTE *)ui_pad_sheet.pan - b), (int)((BYTE *)ui_pad_sheet.zoom - b));
}
static HWND child(const WCHAR *cls, HWND parent, DWORD style, int x, int y, int w, int h)
{ return CreateWindowExW(parent ? 0 : WS_EX_TOPMOST, cls, L"", style | WS_VISIBLE | (parent ? WS_CHILD : WS_POPUP), x, y, w, h, parent, NULL, NULL, NULL); }

/* ---- the events ---- */
static HANDLE go, done;
static BYTE answer, controller[32];
static DWORD WINAPI main_thread(void *arg)
{
    for (;;)
    {
        WaitForSingleObject(go, INFINITE);
        answer = (BYTE)(ULONG_PTR)replaced(controller, NULL, current);
        SetEvent(done);
    }
    return 0;
}
static void pump(int ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(1);
    } while ((int)(end - GetTickCount()) > 0);
}
/* TRUE: the event was used up, winemac.drv does not get it */
static BOOL give(struct event e)
{
    LONG before = original;
    static struct event copy;
    copy = e;
    mac_tick();
    copy.time = mac_time;                         /* another clock */
    current = &copy;
    SetEvent(go);
    while (WaitForSingleObject(done, 0)) pump(1);
    return answer == 1 && original == before;
}
static struct event scroll(int phase, double dx, double dy)
{
    struct event e = { 22, phase, 0, 1 };
    e.dx = dx; e.dy = dy; e.at.x = 150; e.at.y = 120;
    return e;
}
static struct event fingers(int n, double x, double y)
{
    struct event e = { 29 };
    int i;
    e.at.x = 150; e.at.y = 120; e.fingers = n;
    for (i = 0; i < n; i++) { e.touch[i].x = x + i * 0.1; e.touch[i].y = y; }
    return e;
}
static void reset(void)
{
    pump(30);
    memset(&camera, 0, sizeof(camera));
    camera.zoom = 1;
    wheels = plain = orients = downs = ups = moves = away = 0;
}

static struct event left(int type, double dx)
{
    struct event e = { type };
    e.at.x = 150; e.at.y = 120; e.dx = dx; e.buttons = type != 2;
    return e;
}

/* 120 events a second at an even speed, from a thread of its own */
static DWORD WINAPI glide(void *arg)
{
    static struct event e[240];
    double t = ui_pad_now();
    int i;
    for (i = 0; i < 240; i++)
    {
        e[i] = scroll(i ? 4 : 1, 10, 0);
        wait_until(t + i / 120.0);
        e[i].time = t + i / 120.0 - event_clock;
        current = &e[i];
        replaced(controller, NULL, current);
    }
    return 0;
}

static void image(const char *path)
{
    FILE *f = fopen(path, "rb");
    BYTE *file, *mem;
    struct ui_macho_header *h;
    struct ui_pad_image img;
    uint32_t i, pos = sizeof(*h);
    long size;

    if (!f) { check("winemac.so can be read", FALSE); return; }
    fseek(f, 0, SEEK_END); size = ftell(f); rewind(f);
    file = malloc(size);
    size = fread(file, 1, size, f);
    fclose(f);
    mem = VirtualAlloc(NULL, 64 << 20, MEM_COMMIT, PAGE_READWRITE);
    h = (void *)file;
    for (i = 0; i < h->ncmds; i++)
    {
        struct ui_macho_segment *s = (void *)(file + pos);
        if (s->cmd == 0x19) memcpy(mem + s->vmaddr, file + s->fileoff, s->filesize);
        pos += s->size;
    }
    check("winemac.so: pointer to dlsym", ui_pad_import(mem, "_dlsym", &img) != NULL);
    check("winemac.so: _retina_on and _macdrv_desktop_offset", ui_pad_symbol(&img, "_retina_on") &&
          ui_pad_symbol(&img, "_macdrv_desktop_offset") && !ui_pad_symbol(&img, "_nothing"));
    check("winemac.so: an unknown import is not found", !ui_pad_import(mem, "_nothing", &img));
}

int main(int argc, char **argv)
{
    static BYTE retina;
    static struct ui_pad_pair offset = { 10, 20 };
    WNDCLASSW wc = { 0 };
    HWND view;
    struct event e;
    POINT p;
    int i, n;
    BOOL ok;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1) image(argv[1]);

    ui_pad.on = TRUE;
    event_clock = ui_pad_now() - 5000;      /* never negative, however short this computer has been on */
    if (argc > 2) sheet_module(argv[2]);
    ui_pad_sheet.level = manip_level; ui_pad_sheet.pan = manip_pan; ui_pad_sheet.zoom = manip_zoom;
    ui_pad.two = UI_PAD_PAN;
    ui_pad.three = UI_PAD_TURN;
    ui_pad.dlsym = mac_dlsym;
    ui_pad.retina = &retina;
    ui_pad.offset = &offset;
    ui_pad.view_proc = visual_proc;
    ui_pad.view_can = visual_can;
    ui_pad.zoom = visual_zoom;
    ui_pad.orient = visual_orient;

    wc.lpfnWndProc = view_proc;
    wc.lpszClassName = L"Jupiter 3D View";
    RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"TestOther";
    RegisterClassW(&wc);
    view = CreateWindowExW(WS_EX_TOPMOST, L"Jupiter 3D View", L"", WS_POPUP | WS_VISIBLE, 100, 50, 400, 300, NULL, NULL, NULL, NULL);
    CreateWindowExW(WS_EX_TOPMOST, L"TestOther", L"", WS_POPUP | WS_VISIBLE, 600, 50, 100, 100, NULL, NULL, NULL, NULL);
    SendMessageW(view, WM_MOUSEMOVE, 0, 0);
    for (i = 0; i < 200 && !replaced; i++) pump(10);
    check("handleEvent: is replaced", replaced != NULL);
    if (!replaced) return 1;
    go = CreateEventW(NULL, FALSE, FALSE, NULL);
    done = CreateEventW(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, main_thread, NULL, 0, NULL));
    p.x = 140; p.y = 100;
    if (WindowFromPoint(p) != view) { printf("skip  no window on this screen\n"); return 1; }

    reset();
    ok = give(scroll(1, 0.5, 0));
    for (i = 0; i < 100; i++) ok &= give(scroll(4, 0.5, -0.25));
    ok &= give(scroll(8, 0, 0));
    pump(30);
    check("two fingers: used up", ok);
    check("two fingers: every fraction of a pixel arrives", camera.x == 50 && camera.y == -25);
    check("two fingers: no zoom, and nothing else of the wheel left in the camera", camera.zoom == 1 && !camera.rest[5]);
    check("two fingers: Solid Edge sees a wheel, no button", wheels && orients == wheels && !downs && !plain);
    e = scroll(0, 0, 9); e.momentum = 4;
    check("two fingers: the momentum is dropped", give(e) && camera.y == -25);

    reset(); retina = 1;
    e = scroll(1, 3, 4); e.at.x = 80; e.at.y = 70;                     /* (80-10)*2, (70-20)*2 = 140, 100 */
    ok = give(e); e = scroll(8, 0, 0); give(e); pump(30);
    check("retina: position and movement count double", ok && camera.x == 6 && camera.y == 8);
    retina = 0;

    reset();
    e = scroll(0, 0, 1); e.precise = 0;
    ok = !give(e);
    e = scroll(0, 0, 1);
    check("a mouse wheel goes to winemac.drv, also with a smooth driver", ok && !give(e) && !wheels);
    SendMessageW(view, WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(150, 100));
    check("a mouse wheel zooms as before", plain == 1 && camera.zoom == 1.2 && !orients);

    reset();
    e = scroll(1, 5, 5); e.at.x = 650; e.at.y = 100;
    ok = !give(e); e.phase = 4; ok &= !give(e); e.phase = 8; ok &= !give(e);
    check("over another window: left to winemac.drv", ok && !wheels);
    e = scroll(1, 5, 5); e.buttons = 1;
    ok = !give(e); give(scroll(8, 0, 0));
    check("with a mouse button down: left to winemac.drv", ok && !wheels);
    EnableWindow(view, FALSE);
    ok = !give(scroll(1, 5, 5)); give(scroll(8, 0, 0));
    EnableWindow(view, TRUE);
    check("view disabled by a dialog: left alone", ok && !wheels);

    reset();
    e = scroll(1, 0, 0); e.type = 30; e.mag = 0.1;
    ok = give(e); e.phase = 4; e.mag = 0.05; for (i = 0; i < 4; i++) ok &= give(e);
    e.phase = 8; e.mag = 0; ok &= give(e); pump(30);
    check("pinch: zooms by the sum", ok && fabs(camera.zoom - exp(0.3)) < 1e-6 && !camera.x);
    check("pinch: at the pointer", zoom_at.x == 40 && zoom_at.y == 50);

    reset();
    check("three fingers: the view is asked to report them", touch_views > 0);
    give(fingers(2, 0.3, 0.5)); give(fingers(3, 0.3, 0.5)); pump(20);
    check("three fingers: resting is not a drag", !downs);
    n = 0;
    for (i = 1; i <= 10; i++)
    {
        give(fingers(3, 0.3 + i * 0.01, 0.5 + i * 0.005));
        pump(5);
        if (i == 5) { SendMessageW(view, WM_MOUSEMOVE, 0, MAKELPARAM(9, 9)); n = away; }
    }
    give(fingers(0, 0, 0)); pump(30);
    check("three fingers: one drag with the middle button", downs == 1 && ups == 1 && moves > 3);
    check("three fingers: from the pointer, over the full distance", down_x == 40 && down_y == 50 &&
          abs(up_x - (40 + 160)) <= 1 && abs(up_y - (50 - 60)) <= 1);
    check("three fingers: a stray move of the mouse does not end it", n == 0);
    SendMessageW(view, WM_MOUSEMOVE, 0, MAKELPARAM(9, 9));
    check("afterwards the mouse moves as before", away == 1);

    reset();
    give(fingers(3, 0.3, 0.5)); give(fingers(3, 0.5, 0.5)); pump(20);
    e = fingers(0, 0, 0); e.type = 3; ok = !give(e); pump(20);
    check("a click with the right button ends the drag and arrives", ok && downs == 1 && ups == 1);
    give(fingers(0, 0, 0));

    /* macOS's three-finger drag: the button is down before any touch is reported */
    reset();
    check("the trackpad is asked for the number of fingers", watched && contacts);
    touch_report("444");
    ok = give(left(1, 0));
    for (i = 0; i < 10; i++) ok &= give(left(6, 7));
    ok &= give(left(2, 0)); pump(40);
    check("three-finger drag of macOS: turns, and Windows sees no left button", ok && downs == 1 && ups == 1 && up_x == 40 + 70 && !away);
    check("three-finger drag of macOS: the next move of the mouse is absolute", controller[16] == 1);
    touch_report("4"); pump(200);
    reset();
    ok = !give(left(1, 0)); ok &= !give(left(6, 7)); ok &= !give(left(2, 0)); pump(20);
    check("a click and drag with one finger is left alone", ok && !downs);
    touch_report("444");
    e = left(1, 0); e.at.x = 650; ok = !give(e); ok &= !give(left(6, 7)); ok &= !give(left(2, 0)); pump(20);
    check("three-finger drag of macOS over another window is left alone", ok && !downs);

    /* right after a pan the fingers of that pan are still among the contacts */
#define DRAG(result) do { ok = give(left(1, 0)); ok &= give(left(6, 7)); ok &= give(left(2, 0)); pump(30); ok = ok == (result) && downs == (result); } while (0)
    pump(200); reset(); touch_report("66444"); DRAG(1);
    check("three fingers right after a pan: turns", ok);
    pump(200); reset(); touch_report("444"); pump(100); touch_report("44"); DRAG(1);
    check("three fingers, one just lifted: turns", ok);
    pump(200); reset(); touch_report("664"); DRAG(0);
    check("one finger right after a pan: a normal click", ok);
    touch_report("444"); pump(300); touch_report("4"); reset(); DRAG(0);
    check("a click some time after three fingers is a normal click", ok);
    touch_report("444"); touch_report(""); pump(300); reset(); DRAG(0);
    check("the mouse some time after three fingers is a normal click", ok);
    pump(200);
    touch_report("444");

    /* a file has just been opened: its view has had no message yet that Solid Edge passes on */
    {
        HWND fresh = child(L"Jupiter 3D View", NULL, 0, 100, 50, 400, 300);
        reset();
        ok = WindowFromPoint(p) == fresh && give(left(1, 0));
        for (i = 0; i < 10; i++) ok &= give(left(6, 7));
        ok &= give(left(2, 0)); pump(40);
        check("a view that has just opened: the first three-finger drag turns", ok && downs == 1 && ups == 1 && up_x == 40 + 70);
        touch_report("");
        DestroyWindow(fresh);
        fresh = child(L"Jupiter 3D View", NULL, 0, 100, 50, 400, 300);
        reset();
        ok = WindowFromPoint(p) == fresh && give(scroll(1, 5, 0)); ok &= give(scroll(4, 5, 0)); give(scroll(8, 0, 0)); pump(30);
        check("a view that has just opened: the first two-finger pan pans", ok && camera.x == 10);
        DestroyWindow(fresh);
    }

    reset(); ui_pad.three = UI_PAD_PAN;
    give(fingers(3, 0.3, 0.5)); give(fingers(3, 0.4, 0.5)); give(fingers(0, 0, 0)); pump(30);
    check("three fingers set to pan", !downs && abs(camera.x - 160) <= 1);
    ui_pad.three = UI_PAD_TURN;

    reset();
    e = scroll(1, 20, 0); e.flags = 1 << 19; ok = give(e);
    ok &= give(scroll(4, 20, 0)); ok &= give(scroll(8, 0, 0)); pump(30);
    check("Option and two fingers turn", ok && downs == 1 && ups == 1 && up_x == 80 && !camera.x);

    reset(); ui_pad.two = UI_PAD_OFF;
    ok = !give(scroll(1, 5, 5)); ok &= !give(scroll(4, 5, 5)); ok &= !give(scroll(8, 0, 0));
    check("two fingers switched off: left to winemac.drv", ok && !wheels);
    check("ui_pad_choice", ui_pad_choice(NULL, 7) == 7 && ui_pad_choice("Turn", 0) == UI_PAD_TURN && !ui_pad_choice("0", 1));

    /* drafts */
    {
        HWND sheet;
        ui_pad.two = UI_PAD_PAN;
#define AT(e, h) do { RECT r; GetWindowRect(h, &r); (e).at.x = r.left + 20 + offset.x; (e).at.y = r.top + 15 + offset.y; } while (0)
        wc.lpfnWndProc = sheet_proc; wc.lpszClassName = L"SheetClient"; RegisterClassW(&wc);
        sheet = child(L"SheetClient", NULL, 0, 700, 50, 200, 200);
        e = scroll(1, 3, -2); AT(e, sheet); ok = give(e);
        for (i = 0; i < 9; i++) ok &= give(scroll(4, 3, -2));
        ok &= give(scroll(8, 0, 0)); pump(30);
        check("draft: two fingers pan, no zoom", ok && !sheet_pan.x && !sheet_pan.y && fabs(sheet_x - 30) < 1e-6 &&
              fabs(sheet_y + 20) < 1e-6 && sheet_level == 100);
        sheet_x = sheet_y = 0; sheet_least = 80;
        e = scroll(1, 3, -2); AT(e, sheet); ok = give(e);
        ok &= give(scroll(8, 0, 0)); pump(60);
        check("draft: at the smallest level Pan does it", ok && sheet_pan.x == 3 && sheet_pan.y == -2 && sheet_level == 100 && fabs(sheet_x) < 1e-6);
        sheet_least = 0;
        e = scroll(1, 0, 0); e.type = 30; e.mag = 0.2; AT(e, sheet); ok = give(e);
        e.phase = 8; e.mag = 0; ok &= give(e); pump(30);
        check("draft: pinch zooms at the pointer", ok && fabs(sheet_level - 100 * exp(0.2)) < 1e-3 && sheet_at.x == 20 && sheet_at.y == 15);
        sheet_level = 100;
        SendMessageW(sheet, WM_MOUSEWHEEL, MAKEWPARAM(0, 120), 0);
        check("draft: the wheel of a mouse zooms as before", sheet_level == 125 && sheet_plain == 1 && sheet_at.x == 1);
        touch_report("444");
        e = left(1, 0); AT(e, sheet); ok = !give(e); ok &= !give(left(2, 0)); touch_report("");
        check("draft: three fingers are left to macOS", ok);
        check("nothing of this reached the 3D view", !downs && camera.zoom == 1);
    }

    /* the unevenness: a frame of 12.5 ms and a report every 8.3 ms */
    {
        HANDLE t;
        double worst = 0, sum = 0;
        int off = 0;
        reset(); ui_pad.two = UI_PAD_PAN; frame_ms = 12.5; nsteps = 0;
        t = CreateThread(NULL, 0, glide, NULL, 0, NULL);
        while (WaitForSingleObject(t, 0)) pump(1);
        pump(60); frame_ms = 0;
        for (i = 10; i < nsteps - 10; i++)
        {
            double speed = steps[i].x / (steps[i].time - steps[i - 1].time) / 1200;
            if (fabs(speed - 1) > worst) worst = fabs(speed - 1);
            off += fabs(speed - 1) > 0.2;
            sum += fabs(speed - 1);
        }
        printf("      %d frames, speed off by %.0f%% on average, %.0f%% at worst\n", nsteps, 100 * sum / (nsteps - 20), 100 * worst);
        check("even fingers move the model evenly", nsteps > 100 && sum / (nsteps - 20) < 0.08 && off < nsteps / 20);
        check("and all the way", camera.x == 2400);
    }

    printf(failed ? "FAILED\n" : "all passed\n");
    ExitProcess(failed);
}
