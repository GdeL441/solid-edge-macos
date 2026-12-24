/* macOS side of the trackpad gestures (ui_pad.h has the overview; docs/trackpad.md).
 *
 * A file of its own because these functions use the calling convention of macOS: GCC 13 crashes when they share a file with
 * memdc_gl.c. All but ui_pad_unix_* run on the main thread of macOS, which Windows knows nothing about: only macOS functions
 * and plain memory here, no Windows calls and nothing from the C library.
 */
#include "ui_pad_mac.h"

struct ui_pad_state ui_pad;

static const char *const ui_pad_names[] =
{
    "objc_getClass", "sel_registerName", "class_getInstanceMethod", "method_getImplementation", "method_setImplementation",
    "objc_msgSend", "dispatch_semaphore_create", "dispatch_semaphore_signal", "dispatch_semaphore_wait",
    "CGEventGetLocation", "usleep", "class_getInstanceVariable", "ivar_getOffset", "dlopen",
    "clock_gettime_nsec_np"
};
_Static_assert(sizeof(ui_pad_names) / sizeof(ui_pad_names[0]) == UI_PAD_NAMES &&
               sizeof(struct ui_pad_mac) == UI_PAD_NAMES * sizeof(void *), "ui_pad_names and struct ui_pad_mac differ");

static const char *const ui_pad_selectors[S_LAST] =
{
    "type", "phase", "momentumPhase", "hasPreciseScrollingDeltas", "scrollingDeltaX", "scrollingDeltaY", "magnification",
    "modifierFlags", "CGEvent", "pressedMouseButtons", "window", "timestamp", "contentView", "subviews",
    "setAllowedTouchTypes:", "count", "objectAtIndex:", "touchesMatchingPhase:inView:", "allObjects", "isResting",
    "normalizedPosition", "deviceSize", "deltaX", "deltaY"
};

#define UI_PAD_SEND(type, ...) ((type (UI_UNIX *)(void *, void *, ##__VA_ARGS__))ui_pad.mac.send)
#define UI_PAD_LONG(obj, s)   UI_PAD_SEND(uint64_t)(obj, ui_pad.sel[s])
#define UI_PAD_BOOL(obj, s)   UI_PAD_SEND(BYTE)(obj, ui_pad.sel[s])
#define UI_PAD_DOUBLE(obj, s) UI_PAD_SEND(double)(obj, ui_pad.sel[s])
#define UI_PAD_PTR(obj, s)    UI_PAD_SEND(void *)(obj, ui_pad.sel[s])
#define UI_PAD_PAIR(obj, s)   UI_PAD_SEND(struct ui_pad_pair)(obj, ui_pad.sel[s])

static UI_UNIX int ui_pad_over(void *cg);

/* What is under the pointer? Another thread has to find out; it takes well under a millisecond. */
static UI_UNIX int ui_pad_ask(void *event)
{
    void *cg = UI_PAD_PTR(event, S_CGEVENT);

    if (!cg || (!ui_pad.held && UI_PAD_LONG(ui_pad.events, S_BUTTONS))) return UI_PAD_OTHER;    /* no gestures while a button is down */
    return ui_pad_over(cg);
}

static UI_UNIX int ui_pad_over(void *cg)
{
    struct ui_pad_pair p;
    LONG id;
    int i;

    p = ui_pad.mac.location(cg);
    p.x -= ui_pad.offset->x;
    p.y -= ui_pad.offset->y;
    if (*ui_pad.retina) { p.x *= 2; p.y *= 2; }
    ui_pad.x = (LONG)p.x;
    ui_pad.y = (LONG)p.y;
    id = InterlockedIncrement(&ui_pad.asked);
    ui_pad.mac.semSignal(ui_pad.sem);
    for (i = 0; i < 300 && ui_pad.answered != id; i++) ui_pad.mac.usleep(200);
    return ui_pad.answered == id ? ui_pad.over : UI_PAD_OTHER;
}

static UI_UNIX void ui_pad_move(void *event, int what, double dx, double dy)
{
    struct ui_pad_track *t = what == UI_PAD_PAN ? &ui_pad.pan : &ui_pad.turn;
    LONG n = t->n, now = n % UI_PAD_TRACK, before = (n + UI_PAD_TRACK - 1) % UI_PAD_TRACK;
    double k = (*ui_pad.retina ? 2 : 1) * UI_PAD_SUB;

    t->at[now].time = UI_PAD_DOUBLE(event, S_TIME);
    t->at[now].x = t->at[before].x + (LONG64)(dx * k);
    t->at[now].y = t->at[before].y + (LONG64)(dy * k);
    InterlockedExchange(&t->n, n + 1);
    ui_pad.mac.semSignal(ui_pad.sem);
}

static UI_UNIX void ui_pad_turn(BOOL on)
{
    if (ui_pad.turning == on) return;
    InterlockedExchange(&ui_pad.turning, on);
    ui_pad.mac.semSignal(ui_pad.sem);
}

/* macOS only reports the fingers to views that ask for them. */
static UI_UNIX void ui_pad_want_touches(void *view, int depth)
{
    void *subs;
    uint64_t i, n;

    if (!view) return;
    UI_PAD_SEND(void, uint64_t)(view, ui_pad.sel[S_SETTOUCH], 2);   /* NSTouchTypeMaskIndirect */
    if (!depth || !(subs = UI_PAD_PTR(view, S_SUBVIEWS))) return;
    n = UI_PAD_LONG(subs, S_COUNT);
    for (i = 0; i < n && i < 64; i++)
        ui_pad_want_touches(UI_PAD_SEND(void *, uint64_t)(subs, ui_pad.sel[S_AT], i), depth - 1);
}

static UI_UNIX void ui_pad_fingers(void *event)
{
    struct ui_pad_pair sum = { 0, 0 }, size = { 0, 0 }, p;
    void *set = UI_PAD_SEND(void *, uint64_t, void *)(event, ui_pad.sel[S_TOUCHES], 7, NULL);   /* began, moved, stationary */
    void *all = set ? UI_PAD_PTR(set, S_ALL) : NULL;
    uint64_t i, n = all ? UI_PAD_LONG(all, S_COUNT) : 0;
    int fingers = 0;

    for (i = 0; i < n && i < 16; i++)
    {
        void *touch = UI_PAD_SEND(void *, uint64_t)(all, ui_pad.sel[S_AT], i);
        if (UI_PAD_BOOL(touch, S_RESTING)) continue;
        p = UI_PAD_PAIR(touch, S_NORM);
        size = UI_PAD_PAIR(touch, S_DEVICE);
        sum.x += p.x;
        sum.y += p.y;
        fingers++;
    }
    if (fingers > ui_pad.most_fingers) ui_pad.most_fingers = fingers;
    if (ui_pad.held) { ui_pad.fingers = fingers; return; }       /* ui_pad_left follows the pointer until the button is up */
    if (fingers == 3)
    {
        sum.x /= 3;
        sum.y /= 3;
        if (ui_pad.fingers != 3)
        {
            ui_pad.drag = ui_pad_ask(event) == UI_PAD_VIEW ? ui_pad.three : UI_PAD_OFF;
            if (ui_pad.drag == UI_PAD_TURN) ui_pad_turn(TRUE);
        }
        else if (ui_pad.drag && (sum.x != ui_pad.last.x || sum.y != ui_pad.last.y))
            ui_pad_move(event, ui_pad.drag, (sum.x - ui_pad.last.x) * size.x * UI_PAD_TOUCH,
                        (ui_pad.last.y - sum.y) * size.y * UI_PAD_TOUCH);
        ui_pad.last = sum;
    }
    else if (ui_pad.drag)
    {
        ui_pad.drag = UI_PAD_OFF;
        ui_pad_turn(FALSE);
    }
    ui_pad.fingers = fingers;
}

/* ---- how many fingers are on the trackpad, asked of macOS's own library for it ----
 * With macOS's three-finger drag on, the left button is down before the touches come as events. */
static UI_UNIX double ui_pad_uptime(void) { return ui_pad.mac.clock(8) / 1e9; }     /* CLOCK_UPTIME_RAW, as in NSEvent's timestamp */

/* Fingers that have just been lifted or hover are reported too, so after a pan `n` can be 4 or 5 with three fingers down. */
static UI_UNIX int ui_pad_contacts(void *device, void *contacts, int n, double time, int frame)
{
    int i, touching = contacts ? 0 : n;

    for (i = 0; contacts && i < n && i < 16; i++)
    {
        int state = *(int *)((BYTE *)contacts + i * 96 + 20);
        if (state < 0 || state > 7) { touching = n; break; }        /* not the structure we know */
        touching += state == 3 || state == 4;                       /* lands, touches */
    }
    if (touching >= 3)
    {
        double now = ui_pad_uptime();
        if (now - ui_pad.three_until > 0.05) ui_pad.three_from = now;
        ui_pad.three_until = now;
    }
    ui_pad.touching = touching;
    ui_pad.contacts = n;
    ui_pad.frames++;
    return 0;
}

static UI_UNIX void ui_pad_watch(void)
{
    static const char path[] = "/System/Library/PrivateFrameworks/MultitouchSupport.framework/MultitouchSupport";
    void *lib = ui_pad.three ? ui_pad.mac.dlopen(path, 1) : NULL, *list;
    void *(UI_UNIX *devices)(void);
    void (UI_UNIX *reports)(void *, void *), (UI_UNIX *start)(void *, int);
    uint64_t i, n;

    if (!lib) return;
    devices = (void *)ui_pad.dlsym(lib, "MTDeviceCreateList");
    reports = (void *)ui_pad.dlsym(lib, "MTRegisterContactFrameCallback");
    start = (void *)ui_pad.dlsym(lib, "MTDeviceStart");
    if (!devices || !reports || !start || !(list = devices())) return;
    n = UI_PAD_LONG(list, S_COUNT);         /* a CFArray is an NSArray; it is kept, as the devices must stay */
    for (i = 0; i < n && i < 8; i++)
    {
        void *device = UI_PAD_SEND(void *, uint64_t)(list, ui_pad.sel[S_AT], i);
        reports(device, (void *)ui_pad_contacts);
        start(device, 0);
    }
}

/* Were three fingers down when this event happened? It may arrive late, and one of them may just have been lifted. */
static UI_UNIX BOOL ui_pad_three_at(void *event)
{
    double now = ui_pad_uptime(), t = UI_PAD_DOUBLE(event, S_TIME);

    if (t > now || t < now - 5) t = now;
    return ui_pad.three_until && ui_pad.three_from <= t + 0.05 && ui_pad.three_until >= t - 0.15;
}

/* The left button. TRUE: it is macOS's three-finger drag over a 3D view and Windows does not get it. */
static UI_UNIX BOOL ui_pad_left(void *self, void *event, uint64_t type)
{
    if (type == 1)                                                  /* down */
    {
        void *cg = UI_PAD_PTR(event, S_CGEVENT);
        BOOL three = ui_pad.three && ui_pad_three_at(event);
        int over = three && cg && !ui_pad.drag ? ui_pad_over(cg) : UI_PAD_OFF;
        ui_pad.held = ui_pad.drag || over == UI_PAD_VIEW;
        if (!ui_pad.held)
        {
            if (three || ui_pad.contacts > 1)
            {
                ui_pad.missed_contacts = ui_pad.contacts;
                ui_pad.missed_touching = ui_pad.touching;
                ui_pad.missed_ms = ui_pad.three_until ? (LONG)min((ui_pad_uptime() - ui_pad.three_until) * 1000, 99999) : -1;
                ui_pad.missed_over = !three ? -1 : ui_pad.answered == ui_pad.asked ? over : -2;
                InterlockedIncrement(&ui_pad.missed);
                ui_pad.mac.semSignal(ui_pad.sem);
            }
            return FALSE;
        }
        InterlockedIncrement(&ui_pad.seen_held);
        ui_pad.drag = ui_pad.three;
        if (ui_pad.drag == UI_PAD_TURN) ui_pad_turn(TRUE);
        return TRUE;
    }
    if (!ui_pad.held) return FALSE;
    if (type == 6)                                                  /* dragged */
    {
        if (ui_pad.drag) ui_pad_move(event, ui_pad.drag, UI_PAD_DOUBLE(event, S_MOVE_X), UI_PAD_DOUBLE(event, S_MOVE_Y));
        return TRUE;
    }
    ui_pad.held = FALSE;                                            /* up */
    ui_pad.drag = UI_PAD_OFF;
    ui_pad_turn(FALSE);
    if (ui_pad.absolute) *((BYTE *)self + ui_pad.absolute) = 1;     /* winemac.drv did not see the pointer move */
    return TRUE;
}

/* TRUE: the event is dealt with */
static UI_UNIX BOOL ui_pad_scroll(void *event)
{
    uint64_t phase, momentum;

    if (!UI_PAD_BOOL(event, S_PRECISE)) return FALSE;               /* a wheel */
    phase = UI_PAD_LONG(event, S_PHASE);
    momentum = UI_PAD_LONG(event, S_MOMENTUM);
    if (!phase && !momentum) return FALSE;                          /* a mouse whose driver scrolls smoothly */
    if (phase & 1)                                                  /* began */
    {
        int what = ui_pad.two, over;
        if (what && (UI_PAD_LONG(event, S_FLAGS) & (1 << 19))) what = what == UI_PAD_PAN ? UI_PAD_TURN : UI_PAD_PAN;
        if (ui_pad.frames == ui_pad.frames_seen) ui_pad_watch();    /* two fingers move, but no reports: as after a sleep */
        ui_pad.frames_seen = ui_pad.frames;
        over = what ? ui_pad_ask(event) : UI_PAD_OTHER;
        ui_pad.scroll = over == UI_PAD_VIEW ? what : over == UI_PAD_SHEET ? UI_PAD_PAN : UI_PAD_OFF;
        if (ui_pad.scroll) InterlockedIncrement(&ui_pad.seen_scroll);
        if (ui_pad.scroll == UI_PAD_TURN) ui_pad_turn(TRUE);
    }
    if (!ui_pad.scroll) return FALSE;
    if (phase & (1 | 4)) ui_pad_move(event, ui_pad.scroll, UI_PAD_DOUBLE(event, S_DX), UI_PAD_DOUBLE(event, S_DY));
    if ((phase & (8 | 16)) && ui_pad.scroll == UI_PAD_TURN) ui_pad_turn(FALSE);
    return TRUE;                                                    /* the model stops when the fingers do: no momentum */
}

static UI_UNIX BOOL ui_pad_pinch(void *event)
{
    uint64_t phase = UI_PAD_LONG(event, S_PHASE);

    if (phase & 1)
    {
        int over = ui_pad_ask(event);
        ui_pad.pinch = over == UI_PAD_VIEW || over == UI_PAD_SHEET;
        if (ui_pad.pinch) InterlockedIncrement(&ui_pad.seen_pinch);
    }
    if (!ui_pad.pinch) return FALSE;
    InterlockedExchangeAdd64(&ui_pad.mag, (LONG64)(UI_PAD_DOUBLE(event, S_MAG) * UI_PAD_MAG));
    ui_pad.mac.semSignal(ui_pad.sem);
    if (phase & (8 | 16)) ui_pad.pinch = 0;
    return TRUE;
}

/* instead of -[WineApplicationController handleEvent:] */
static UI_UNIX BYTE ui_pad_event(void *self, void *cmd, void *event)
{
    uint64_t type = UI_PAD_LONG(event, S_TYPE);

    if (!ui_pad.watched) { ui_pad.watched = TRUE; ui_pad_watch(); }
    if ((type == 1 || type == 2 || type == 6) && ui_pad_left(self, event, type)) return 1;
    if (ui_pad.three && (type == 5 || type == 22 || type == 29))    /* mouse moved, scroll, gesture */
    {
        void *win = UI_PAD_PTR(event, S_WINDOW);
        double now = UI_PAD_DOUBLE(event, S_TIME);
        if (win && (win != ui_pad.touch_window || now - ui_pad.touch_time > 1))
        {
            ui_pad.touch_window = win;
            ui_pad.touch_time = now;
            ui_pad_want_touches(UI_PAD_PTR(win, S_CONTENT), 3);
        }
        if (type == 29)
        {
            InterlockedIncrement(&ui_pad.seen_touch);
            ui_pad_fingers(event);
        }
    }
    if (type == 1 || type == 3 || type == 25)                       /* a button goes down: the end of any drag */
    {
        ui_pad.drag = UI_PAD_OFF;
        ui_pad_turn(FALSE);
    }
    if (type == 22 && ui_pad_scroll(event)) return 1;
    if (type == 30 && ui_pad_pinch(event)) return 1;
    return ui_pad.handle(self, cmd, event);
}

/* ---- called through Wine's way from Windows code to macOS code, on the thread that waits ---- */
UI_UNIX LONG ui_pad_unix_start(void *arg)
{
    void **fn = (void **)&ui_pad.mac, *cls, *method, *var;
    unsigned int i;

    for (i = 0; i < UI_PAD_NAMES; i++)
        if (!(fn[i] = ui_pad.dlsym((void *)-2, ui_pad_names[i]))) return 1 + i;     /* RTLD_DEFAULT */
    for (i = 0; i < S_LAST; i++) ui_pad.sel[i] = ui_pad.mac.selector(ui_pad_selectors[i]);
    if (!(ui_pad.events = ui_pad.mac.getClass("NSEvent"))) return 100;
    if (!(cls = ui_pad.mac.getClass("WineApplicationController"))) return 101;
    if (!(method = ui_pad.mac.method(cls, ui_pad.mac.selector("handleEvent:")))) return 102;
    if ((var = ui_pad.mac.variable(cls, "forceNextMouseMoveAbsolute"))) ui_pad.absolute = ui_pad.mac.variableOffset(var);
    if (!(ui_pad.sem = ui_pad.mac.semCreate(0))) return 103;
    ui_pad.handle = (void *)ui_pad.mac.implementation(method);
    if (!ui_pad.handle) return 104;
    ui_pad.mac.setImplementation(method, (void *)ui_pad_event);
    return 0;
}

UI_UNIX LONG ui_pad_unix_wait(void *arg)
{
    ui_pad.mac.semWait(ui_pad.sem, ~(uint64_t)0);
    return 0;
}
