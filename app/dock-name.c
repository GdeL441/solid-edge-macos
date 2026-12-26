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
 * No file of Wine is changed. Built by app/build-dock-name.sh. Off: SE_DOCK_NAME=0.
 */
#include <dlfcn.h>
#include <errno.h>
#include <spawn.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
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

/* Runs on the main thread when the program is known to macOS (NSApplicationDidFinishLaunching). */
static void set_names(void *center, void *observer, const void *event, const void *object, const void *info)
{
    void *ls, *asn, *name, **key;
    void *(*current_asn)(void);
    int (*set_item)(int, void *, void *, void *, void *);

    (void)center; (void)observer; (void)event; (void)object; (void)info;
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

    (void)argc;
    if (!(dock_name = name_for(argv)) || !(cf = dlopen(COREFOUNDATION, RTLD_LAZY))) return;
    local_center = dlsym(cf, "CFNotificationCenterGetLocalCenter");
    observe = dlsym(cf, "CFNotificationCenterAddObserver");
    cf_string = dlsym(cf, "CFStringCreateWithCString");
    if (!local_center || !observe || !cf_string) return;
    if (!(event = cf_string(NULL, "NSApplicationDidFinishLaunchingNotification", UTF8))) return;
    observe(local_center(), &dock_name, (void *)set_names, event, NULL, 4 /* deliver immediately */);
}
