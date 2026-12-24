#ifndef UI_PAD_MAC_H
#define UI_PAD_MAC_H

/* What ui_pad.h (Windows side) and ui_pad_mac.c (macOS side) of the trackpad gestures share. */
#include <windows.h>
#include <stdint.h>

#define UI_PAD_SUB       256                /* movement is added up in 1/256 pixel */
#define UI_PAD_MAG       1000000            /* and the pinch in millionths */
#define UI_PAD_TOUCH     4                  /* points on the screen per point on the pad, three fingers */
#define UI_UNIX          __attribute__((sysv_abi))

enum { UI_PAD_OFF, UI_PAD_PAN, UI_PAD_TURN };
/* What is under the pointer */
enum { UI_PAD_OTHER, UI_PAD_VIEW, UI_PAD_SHEET };

typedef LONG (WINAPI *ui_pad_view_fn)(HWND, UINT, WPARAM, LPARAM, DWORD, void *, void *, int *, int *, int *, int *);
typedef LONG (WINAPI *ui_pad_can_fn)(HWND, UINT, WPARAM, LPARAM, DWORD);
typedef LONG (WINAPI *ui_pad_zoom_fn)(void *, double, const POINT *);
typedef LONG (WINAPI *ui_pad_orient_fn)(void *, int, const POINT *, const POINT *, const POINT *);
typedef LONG (WINAPI *ui_pad_unix_fn)(UINT64, unsigned int, void *);

struct ui_pad_pair { double x, y; };        /* CGPoint, NSPoint, NSSize */

/* The macOS functions in use, in the order of ui_pad_names. */
struct ui_pad_mac
{
    void *(UI_UNIX *getClass)(const char *);
    void *(UI_UNIX *selector)(const char *);
    void *(UI_UNIX *method)(void *, void *);
    void *(UI_UNIX *implementation)(void *);
    void *(UI_UNIX *setImplementation)(void *, void *);
    void *send;                             /* objc_msgSend */
    void *(UI_UNIX *semCreate)(intptr_t);
    intptr_t (UI_UNIX *semSignal)(void *);
    intptr_t (UI_UNIX *semWait)(void *, uint64_t);
    struct ui_pad_pair (UI_UNIX *location)(void *);
    int (UI_UNIX *usleep)(unsigned int);
    void *(UI_UNIX *variable)(void *, const char *);
    intptr_t (UI_UNIX *variableOffset)(void *);
    void *(UI_UNIX *dlopen)(const char *, int);
    uint64_t (UI_UNIX *clock)(int);
};
#define UI_PAD_NAMES 15                     /* members of ui_pad_mac */

enum { S_TYPE, S_PHASE, S_MOMENTUM, S_PRECISE, S_DX, S_DY, S_MAG, S_FLAGS, S_CGEVENT, S_BUTTONS, S_WINDOW, S_TIME, S_CONTENT,
       S_SUBVIEWS, S_SETTOUCH, S_COUNT, S_AT, S_TOUCHES, S_ALL, S_RESTING, S_NORM, S_DEVICE,
       S_MOVE_X, S_MOVE_Y, S_LAST };

/* Where the fingers have been, for ui_pad_where(). One thread writes, one reads. */
#define UI_PAD_TRACK     64
struct ui_pad_track
{
    struct { double time; LONG64 x, y; } at[UI_PAD_TRACK];      /* time of macOS in seconds; sum of all movement so far */
    volatile LONG n;                        /* written so far */
    LONG64 done_x, done_y;                  /* thread of the views: how far it has followed */
};

struct ui_pad_state
{
    BOOL on, log;
    int two, three;                         /* what they do */

    ui_pad_view_fn view_proc;               /* Visual.dll */
    ui_pad_can_fn view_can;
    ui_pad_zoom_fn zoom;
    ui_pad_orient_fn orient;
    volatile LONG started;                  /* 1 once, -1 failed */
    HWND window;                            /* gets the wake-ups, on the thread of the views */

    /* macOS side */
    void *(UI_UNIX *dlsym)(void *, const char *);
    struct ui_pad_mac mac;
    void *sel[S_LAST], *events, *sem;       /* events: class NSEvent */
    BOOL (UI_UNIX *handle)(void *, void *, void *);   /* the replaced method */
    const BYTE *retina;
    const struct ui_pad_pair *offset;
    int scroll, pinch;                      /* what the gesture in progress does, UI_PAD_OFF: not ours */
    int fingers, drag;                      /* three fingers */
    struct ui_pad_pair last;
    void *touch_window;
    double touch_time;
    BOOL watched, held;                              /* macOS drags with three fingers: it has pressed the left button, Windows was not told */
    intptr_t absolute;                      /* offset of WineApplicationController's forceNextMouseMoveAbsolute, or 0 */
    volatile LONG contacts, frames;         /* fingers on the trackpad, reports about them */
    LONG frames_seen;
    volatile LONG touching;                 /* how many of the contacts really touch */
    volatile double three_from, three_until; /* when three or more last touched, in the time of the events */
    volatile LONG missed, missed_told, missed_contacts, missed_touching, missed_ms, missed_over;    /* for the log */

    /* between the threads */
    volatile LONG asked, answered, over;
    volatile LONG x, y;                     /* pointer, in pixels */
    struct ui_pad_track pan, turn;
    volatile LONG64 mag;
    volatile LONG turning, posted;
    volatile LONG seen_scroll, seen_pinch, seen_touch, most_fingers, seen_held;
    HWND target;                            /* the 3D view or sheet */
    volatile LONG tx, ty;

    /* thread of the views */
    BOOL busy, again, moving, moved, dragging, own;
    int px, py;
    double factor;
    POINT at, drag_from;
    LONG64 rest_x, rest_y, turned_x, turned_y;
    volatile double behind;                 /* clock of Windows minus that of macOS, seconds */
    volatile LONG pan_told, turn_told;      /* reports the thread of the views knows about */
    volatile BOOL fresh;                    /* a new gesture: estimate `behind` again */
    double until;                           /* time up to which the movement has been followed */
    DWORD active;                           /* GetTickCount of the last movement */
};
extern struct ui_pad_state ui_pad;

UI_UNIX LONG ui_pad_unix_start(void *arg);
UI_UNIX LONG ui_pad_unix_wait(void *arg);

#endif
