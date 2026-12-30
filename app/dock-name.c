/* Shows "Solid Edge 2026" and "KeyShot" in the Dock, the menu bar and the app switcher instead of "wine".
 *
 * Wine runs every Windows program with the same loader (lib/wine/x86_64-unix/wine), and macOS names the program after that
 * file. start.sh and app/launcher.sh put this library in DYLD_INSERT_LIBRARIES just before they start Solid Edge. Programs
 * that Solid Edge starts, such as KeyShot, inherit it. It does three things for the programs in the list below:
 *
 * 1. File name, for the Dock. app/loader-names.sh puts copies of the loader with the right names next to it. When Wine
 *    starts the loader for a program in the list, the library starts the copy instead. Without a copy, "wine" is started.
 * 2. Bundle name, for the menu bar. The bold name next to the Apple logo, "Hide ..." and "Quit ..." come from CFBundleName,
 *    which is "Wine" in the loader. When the Mac side of the program has started, just before Wine makes the menu, the
 *    library changes it in the memory of the program.
 * 3. Display name, for when there is no copy: the library gives macOS the name with a private LaunchServices call (macOS
 *    has no public one). If a macOS update removes that call, this step does nothing.
 *
 * For KeyShot it does one more thing: while a window is dragged larger, macOS shows the window's own background until
 * KeyShot has drawn the new part, and a strip that Wine fills in beforehand. Both are white; with KeyShot's dark theme
 * they become dark (a new theme counts from the next start). Off: SE_KS_BACKGROUND=0. See docs/keyshot-window.md.
 *
 * No file of Wine is changed. Built by app/build-dock-name.sh. Off: SE_DOCK_NAME=0.
 */
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/time.h>
#include <unistd.h>

#define COREFOUNDATION "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation"
#define CORESERVICES "/System/Library/Frameworks/CoreServices.framework/CoreServices"
#define UTF8 0x08000100u
#define DEFAULT_SESSION (-2)

static const struct { const char *exe, *name; } programs[] =
{
    { "Edge.exe",    "Solid Edge 2026" },
    { "keyshot.exe", "KeyShot" },
};

/* The arguments are "wine <path of the .exe> ...", as a macOS or a Windows path. */
static const char *name_for(char *const argv[])
{
    const char *file, *p;
    size_t i;

    if (!argv || !argv[0] || !argv[1]) return NULL;
    for (file = p = argv[1]; *p; p++) if (*p == '/' || *p == '\\') file = p + 1;
    for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
        if (!strcasecmp(file, programs[i].exe)) return programs[i].name;
    return NULL;
}

/* Writes the path of the renamed loader to buf. 0 when path is not Wine's loader, the program is not in the list or there
 * is no copy. Wine calls this between fork and exec, so only async-signal-safe functions are allowed: no malloc, no stdio. */
static int renamed_loader(const char *path, char *const argv[], char buf[MAXPATHLEN])
{
    static const char loader[] = "/x86_64-unix/wine";
    const char *name = name_for(argv);
    size_t len, dir, name_len;
    int saved = errno, found;

    if (!name || !path || (len = strlen(path)) < sizeof(loader) - 1) return 0;
    if (strcmp(path + len - (sizeof(loader) - 1), loader)) return 0;
    dir = len - strlen("wine");
    name_len = strlen(name);
    if (dir + name_len >= MAXPATHLEN) return 0;
    memcpy(buf, path, dir);
    memcpy(buf + dir, name, name_len + 1);
    found = !access(buf, X_OK);
    errno = saved;
    return found;
}

/* The two calls with which Wine's ntdll.so starts the loader. If the copy does not start, the original does. */
static int my_execv(const char *path, char *const argv[])
{
    char buf[MAXPATHLEN];
    int saved = errno;

    if (renamed_loader(path, argv, buf))
    {
        execv(buf, argv);
        errno = saved;
    }
    return execv(path, argv);
}

static int my_posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                          const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    char buf[MAXPATHLEN];

    if (renamed_loader(path, argv, buf) && !posix_spawn(pid, buf, actions, attr, argv, envp)) return 0;
    return posix_spawn(pid, path, actions, attr, argv, envp);
}

/* dyld sends the calls of all other images to the functions above; calls in this file still go to the real ones. */
__attribute__((used, section("__DATA,__interpose"))) static const struct { const void *replacement, *original; } interpose[] =
{
    { (const void *)my_execv,       (const void *)execv },
    { (const void *)my_posix_spawn, (const void *)posix_spawn },
};

static const char *dock_name;
static int keyshot;
static int background; /* KeyShot with the dark theme */
static void *(*cf_string)(void *, const char *, unsigned int);

/* The dictionary is the one macOS reads from; Wine sets the icon of the program in it in the same way. */
static void set_bundle_name(void *name)
{
    void *cf = dlopen(COREFOUNDATION, RTLD_LAZY), *bundle, *dict, **key;
    void *(*main_bundle)(void), *(*info_dictionary)(void *);
    void (*set_value)(void *, const void *, const void *);

    if (!cf) return;
    main_bundle = dlsym(cf, "CFBundleGetMainBundle");
    info_dictionary = dlsym(cf, "CFBundleGetInfoDictionary");
    set_value = dlsym(cf, "CFDictionarySetValue");
    key = dlsym(cf, "kCFBundleNameKey");
    if (!main_bundle || !info_dictionary || !set_value || !key) return;
    if ((bundle = main_bundle()) && (dict = info_dictionary(bundle))) set_value(dict, *key, name);
}

/* KeyShot keeps its theme in a settings file in the Wine prefix. */
static int dark_theme(void)
{
    static const char setting[] = "<colortheme>Dark<";
    const char *prefix = getenv("WINEPREFIX");
    char path[MAXPATHLEN], line[1024];
    int found = 0;
    FILE *file;

    if (!prefix || snprintf(path, sizeof(path), "%s/drive_c/users/Public/Documents/KeyShot Studio/KSSettings.xml", prefix)
            >= (int)sizeof(path) || !(file = fopen(path, "r"))) return 0;
    while (!found && fgets(line, sizeof(line), file)) found = strstr(line, setting) != NULL;
    fclose(file);
    return found;
}

static void *objc, *dark_color;

static void *symbol(const char *name)
{
    if (!objc) objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY);
    return objc ? dlsym(objc, name) : NULL;
}

static void *selector(const char *name)
{
    void *(*register_name)(const char *) = symbol("sel_registerName");
    return register_name ? register_name(name) : NULL;
}

static void *(*real_background_color)(void *, void *);

/* Only Wine's own question gets the dark colour; macOS uses the same call for the title bar. */
static void *my_background_color(void *class, void *name)
{
    Dl_info caller;

    if (dladdr(__builtin_return_address(0), &caller) && caller.dli_fname && strstr(caller.dli_fname, "/winemac.so")) return dark_color;
    return real_background_color(class, name);
}

/* Wine makes the picture of a window larger than the window and fills it with the colour that macOS gives for window
 * backgrounds, which it asks for once. Runs on the main thread before Wine makes its first window. */
static void use_dark_background(void)
{
    void *(*get_class)(const char *) = symbol("objc_getClass"), *(*class_method)(void *, void *) = symbol("class_getClassMethod");
    void *(*replace)(void *, void *) = symbol("method_setImplementation"), *(*current)(void *) = symbol("method_getImplementation");
    void *send = symbol("objc_msgSend"), *color_class, *method;

    if (!get_class || !class_method || !replace || !current || !send || !(color_class = get_class("NSColor"))) return;
    if (!(method = class_method(color_class, selector("windowBackgroundColor")))) return;
    dark_color = ((void *(*)(void *, void *, double, double, double, double))send)(color_class,
        selector("colorWithSRGBRed:green:blue:alpha:"), 0.17, 0.17, 0.17, 1.0);
    if (!dark_color) return;
    dark_color = ((void *(*)(void *, void *))send)(dark_color, selector("retain"));
    real_background_color = (void *(*)(void *, void *))current(method);
    replace(method, (void *)my_background_color);
}

/* Runs on the main thread when the user starts to drag the edge of a window, which is in object. Only the content gets the
 * colour, not the window, because the title bar would change with it. */
static void darken_window(void *center, void *observer, const void *event, const void *object, const void *info)
{
    void *send = symbol("objc_msgSend"), *(*get)(const void *, void *) = send, *view, *layer;

    (void)center; (void)observer; (void)event; (void)info;
    if (!object || !dark_color || !get) return;
    if (!(view = get(object, selector("contentView"))) || !(layer = get(view, selector("layer")))) return;
    ((void (*)(void *, void *, void *))send)(layer, selector("setBackgroundColor:"), get(dark_color, selector("CGColor")));
}

struct size { double width, height; };
struct rect { double x, y, width, height; };

static struct rect frame_of(void *object)
{
#ifdef __x86_64__
    struct rect (*get)(void *, void *) = symbol("objc_msgSend_stret");
#else
    struct rect (*get)(void *, void *) = symbol("objc_msgSend");
#endif
    return get(object, selector("frame"));
}

static void *view_at(void *list, unsigned long i)
{
    void *send = symbol("objc_msgSend");
    return ((void *(*)(void *, void *, unsigned long))send)(list, selector("objectAtIndex:"), i);
}

static unsigned long count_of(void *list)
{
    void *send = symbol("objc_msgSend");
    return list ? ((unsigned long (*)(void *, void *))send)(list, selector("count")) : 0;
}

static void (*super_set_frame_size)(void *, void *, struct size);

/* Wine's OpenGL takes any difference in height between the Mac window and the program's window for a title bar, and puts the
 * drawing that much lower. It works this out when the program changes the drawing, not when the Mac window changes, so the
 * drawing would stay too low or too high. When the height changes here, the drawing moves along; it is in the right place as
 * soon as the two are equal, which keyshot-fonts/dwrite.c sees to. */
static void set_frame_size(void *view, void *name, struct size size)
{
    void *(*get_class)(const char *) = symbol("objc_getClass"), *drawing_class = get_class("WineMetalGLView");
    void *send = symbol("objc_msgSend"), *list = ((void *(*)(void *, void *))send)(view, selector("subviews"));
    double higher = -frame_of(view).height;
    unsigned long i, count = count_of(list);

    super_set_frame_size(view, name, size);
    higher += frame_of(view).height;
    if (higher == 0 || !drawing_class) return;
    for (i = 0; i < count; i++) {
        void *child = view_at(list, i);
        struct rect frame = frame_of(child);
        if (((signed char (*)(void *, void *, void *))send)(child, selector("isKindOfClass:"), drawing_class))
            ((void (*)(void *, void *, double, double))send)(child, selector("setFrameOrigin:"), frame.x, frame.y + higher);
    }
}

static void keep_drawing_at_top(void)
{
    void *(*get_class)(const char *) = symbol("objc_getClass"), *(*implementation)(void *, void *) = symbol("class_getMethodImplementation");
    int (*add_method)(void *, void *, void *, const char *) = symbol("class_addMethod");
    void *view_class;

    if (!get_class || !implementation || !add_method || !symbol("objc_msgSend") || !(view_class = get_class("WineContentView"))) return;
    super_set_frame_size = (void (*)(void *, void *, struct size))implementation(view_class, selector("setFrameSize:"));
    add_method(view_class, selector("setFrameSize:"), (void *)set_frame_size, "v@:{CGSize=dd}");
}

/* In full screen there is no Dock, so more of the screen can be used. Wine does not notice that this ends with full screen, and
 * keeps it for the next program too. KeyShot's window would become too tall. So Wine is made to look at the screen again, as
 * when a program changes it: when the first window appears, after full screen, and when the Dock or the screen changes. */
static void look_at_screen(void *unused)
{
    void *(*get_class)(const char *) = symbol("objc_getClass"), *send = symbol("objc_msgSend"), *(*get)(void *, void *) = send;
    void *app = get(get_class("NSApplication"), selector("sharedApplication")), *delegate = get(app, selector("delegate"));
    void *changed = selector("sendDisplaysChanged:");

    (void)unused;
    if (delegate && ((signed char (*)(void *, void *, void *))send)(delegate, selector("respondsToSelector:"), changed))
        ((void (*)(void *, void *, signed char))send)(delegate, changed, 1);
}

static void screen_changed(void *center, void *observer, const void *event, const void *object, const void *info)
{
    (void)center; (void)observer; (void)event; (void)object; (void)info;
    if (symbol("objc_getClass") && symbol("objc_msgSend")) dispatch_async_f(dispatch_get_main_queue(), NULL, look_at_screen);
}

static void window_appeared(void *center, void *observer, const void *event, const void *object, const void *info)
{
    static int done;
    if (!done++) screen_changed(center, observer, event, object, info);
}

/* With SE_KS_SIZELOG=<file> the sizes of the Mac windows go to a file, next to those of KeyShot from keyshot-fonts/dwrite.c. */
static FILE *size_log;

static void log_views(void *view, int depth)
{
    void *(*get)(void *, void *) = symbol("objc_msgSend"), *list = get(view, selector("subviews"));
    unsigned long i, count = count_of(list);
    struct rect frame = frame_of(view);

    fprintf(size_log, " [%d %g,%g %gx%g]", depth, frame.x, frame.y, frame.width, frame.height);
    for (i = 0; i < count && depth < 4; i++) log_views(view_at(list, i), depth + 1);
}

static void log_window(void *center, void *observer, const void *event, const void *object, const void *info)
{
    void *send = symbol("objc_msgSend"), *window = (void *)object, *(*get)(void *, void *) = send, *view;
    struct rect frame;
    struct timeval now;

    (void)center; (void)observer; (void)event; (void)info;
    if (!window || !(view = get(window, selector("contentView")))) return;
    if (!((unsigned long (*)(void *, void *))send)(window, selector("styleMask"))) return; /* menus and other popups */
    frame = frame_of(window);
    gettimeofday(&now, NULL);
    fprintf(size_log, "%ld.%03d MAC %ld frame %g,%g %gx%g live %d", (long)now.tv_sec, (int)(now.tv_usec / 1000),
        ((long (*)(void *, void *))send)(window, selector("windowNumber")), frame.x, frame.y, frame.width, frame.height,
        ((signed char (*)(void *, void *))send)(window, selector("inLiveResize")));
    log_views(view, 0);
    fputc('\n', size_log);
}

static int switched_off(const char *name)
{
    const char *value = getenv(name);
    return value && !strcmp(value, "0");
}

/* Runs on the main thread when the program is known to macOS (NSApplicationDidFinishLaunching). */
static void set_names(void *center, void *observer, const void *event, const void *object, const void *info)
{
    void *ls, *asn, *name, **key;
    void *(*current_asn)(void);
    int (*set_item)(int, void *, void *, void *, void *);

    (void)center; (void)observer; (void)event; (void)object; (void)info;
    if (background) use_dark_background();
    if (keyshot && !switched_off("SE_KS_WINDOW")) keep_drawing_at_top();
    if (!(name = cf_string(NULL, dock_name, UTF8))) return;
    set_bundle_name(name);
    if (!(ls = dlopen(CORESERVICES, RTLD_LAZY))) return;
    current_asn = dlsym(ls, "_LSGetCurrentApplicationASN");
    set_item = dlsym(ls, "_LSSetApplicationInformationItem");
    key = dlsym(ls, "_kLSDisplayNameKey");
    if (!current_asn || !set_item || !key || !(asn = current_asn())) return;
    set_item(DEFAULT_SESSION, asn, *key, name, NULL);
}

/* CoreFoundation is only loaded for the programs in the list. */
__attribute__((constructor)) static void start(int argc, char **argv)
{
    void *cf, *event;
    void *(*local_center)(void);
    void (*observe)(void *, const void *, void *, const void *, const void *, long);
    const char *log_path = getenv("SE_KS_SIZELOG");

    (void)argc;
    if (!(dock_name = name_for(argv)) || !(cf = dlopen(COREFOUNDATION, RTLD_LAZY))) return;
    local_center = dlsym(cf, "CFNotificationCenterGetLocalCenter");
    observe = dlsym(cf, "CFNotificationCenterAddObserver");
    cf_string = dlsym(cf, "CFStringCreateWithCString");
    if (!local_center || !observe || !cf_string) return;
    if (!(event = cf_string(NULL, "NSApplicationDidFinishLaunchingNotification", UTF8))) return;
    observe(local_center(), &dock_name, (void *)set_names, event, NULL, 4 /* deliver immediately */);
    if (!(keyshot = !strcmp(dock_name, "KeyShot"))) return;
    if (log_path && *log_path == '/' && (size_log = fopen(log_path, "a"))) {
        setvbuf(size_log, NULL, _IOLBF, 0);
        if ((event = cf_string(NULL, "NSWindowDidResizeNotification", UTF8))) observe(local_center(), &dock_name, (void *)log_window, event, NULL, 4);
        if ((event = cf_string(NULL, "NSWindowDidMoveNotification", UTF8))) observe(local_center(), &dock_name, (void *)log_window, event, NULL, 4);
    }
    if (!switched_off("SE_KS_WINDOW")) {
        if ((event = cf_string(NULL, "NSWindowDidChangeOcclusionStateNotification", UTF8))) observe(local_center(), &dock_name, (void *)window_appeared, event, NULL, 4);
        if ((event = cf_string(NULL, "NSWindowDidExitFullScreenNotification", UTF8))) observe(local_center(), &dock_name, (void *)screen_changed, event, NULL, 4);
        if ((event = cf_string(NULL, "NSApplicationDidChangeScreenParametersNotification", UTF8))) observe(local_center(), &dock_name, (void *)screen_changed, event, NULL, 4);
    }
    background = !switched_off("SE_KS_BACKGROUND") && dark_theme();
    if (background && (event = cf_string(NULL, "NSWindowWillStartLiveResizeNotification", UTF8)))
        observe(local_center(), &dock_name, (void *)darken_window, event, NULL, 4);
}
