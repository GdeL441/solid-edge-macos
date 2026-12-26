/*
 * Minimal Cocoa controller for Solid Edge 2026.app (CFBundleExecutable = SolidEdge2026).
 *
 * Runs as an Accessory app (no duplicate empty Dock icon) and stays alive for the
 * duration of the Solid Edge session so macOS LaunchServices always delivers Finder
 * open-document AppleEvents (odoc / application:openFiles:) to this app rather than
 * to Wine's WineApplication (which does not implement openFiles: and causes macOS to
 * report "Wine cannot open this type of file").
 */
#import <Cocoa/Cocoa.h>
#include <mach-o/dyld.h>
#include <libgen.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

@interface SELauncherDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) NSMutableArray<NSString *> *pendingFiles;
@property (nonatomic, strong) NSTask *mainTask;
@property (nonatomic, assign) BOOL startedMain;
@property (nonatomic, assign) BOOL exiting;
@end

@implementation SELauncherDelegate

- (instancetype)init {
    if ((self = [super init])) {
        _pendingFiles = [NSMutableArray array];
    }
    return self;
}

- (NSString *)launcherScriptPath {
    NSString *exePath = [[NSBundle mainBundle] executablePath];
    NSString *macOSDir = [exePath stringByDeletingLastPathComponent];
    return [macOSDir stringByAppendingPathComponent:@"launcher.sh"];
}

- (void)activateWineProcess {
    for (NSRunningApplication *app in [[NSWorkspace sharedWorkspace] runningApplications]) {
        NSString *bid = app.bundleIdentifier ?: @"";
        NSString *name = app.localizedName ?: @"";
        // Wine's loader has no bundle ID, and dock-name.c gives it the name of the program. Not only the name: this app has it too.
        NSString *path = app.executableURL.path ?: @"";
        if ([path hasSuffix:@"/x86_64-unix/Solid Edge 2026"] ||
            ([path hasSuffix:@"/x86_64-unix/wine"] && [name isEqualToString:@"Solid Edge 2026"]) ||
            [bid isEqualToString:@"org.winehq.wine"] ||
            [bid isEqualToString:@"com.metalsharp.wine.x86_64"] ||
            [name caseInsensitiveCompare:@"wine"] == NSOrderedSame) {
            if (app.activationPolicy == NSApplicationActivationPolicyRegular) {
                [app activateWithOptions:0];
                return;
            }
        }
    }
}

- (void)spawnLauncherWithArgs:(NSArray<NSString *> *)args isMain:(BOOL)isMain {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:[self launcherScriptPath]];
    task.arguments = args;

    if (isMain) {
        self.mainTask = task;
        __weak typeof(self) weakSelf = self;
        task.terminationHandler = ^(NSTask *t) {
            (void)t;
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong typeof(self) strongSelf = weakSelf;
                if (!strongSelf || strongSelf.exiting) return;
                strongSelf.exiting = YES;
                [NSApp terminate:nil];
            });
        };
    }

    NSError *err = nil;
    if (![task launchAndReturnError:&err]) {
        if (isMain) {
            self.exiting = YES;
            [NSApp terminate:nil];
        }
    }
}

- (void)flushPendingFiles {
    NSArray<NSString *> *files = [self.pendingFiles copy];
    [self.pendingFiles removeAllObjects];

    if (!self.startedMain) {
        self.startedMain = YES;
        [self spawnLauncherWithArgs:files isMain:YES];
    } else if (files.count > 0) {
        NSMutableArray<NSString *> *args = [NSMutableArray arrayWithObject:@"--open-existing"];
        [args addObjectsFromArray:files];
        [self spawnLauncherWithArgs:args isMain:NO];
        [self activateWineProcess];
    }
}

- (void)application:(NSApplication *)sender openFiles:(NSArray<NSString *> *)filenames {
    if (filenames.count > 0) {
        [self.pendingFiles addObjectsFromArray:filenames];
    }
    [sender replyToOpenOrPrint:NSApplicationDelegateReplySuccess];
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(flushPendingFiles) object:nil];
    [self performSelector:@selector(flushPendingFiles) withObject:nil afterDelay:0.06];
}

- (BOOL)application:(NSApplication *)sender openFile:(NSString *)filename {
    [self application:sender openFiles:@[filename]];
    return YES;
}

- (void)application:(NSApplication *)application openURLs:(NSArray<NSURL *> *)urls {
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    for (NSURL *u in urls) {
        if (u.isFileURL && u.path.length > 0) {
            [paths addObject:u.path];
        }
    }
    if (paths.count > 0) {
        [self application:application openFiles:paths];
    }
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag {
    (void)sender; (void)flag;
    if (self.startedMain) {
        [self activateWineProcess];
    }
    return NO;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    if (!self.startedMain) {
        [self performSelector:@selector(flushPendingFiles) withObject:nil afterDelay:0.15];
    }
}

@end

int main(int argc, const char *argv[]) {
    /* Only bypass NSApplication if invoked directly from CLI with real non-flag arguments. */
    BOOL hasCliFiles = NO;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-') {
            hasCliFiles = YES;
            break;
        }
    }
    if (hasCliFiles) {
        char exeBuf[PATH_MAX];
        uint32_t sz = sizeof(exeBuf);
        if (_NSGetExecutablePath(exeBuf, &sz) == 0) {
            char *dir = dirname(exeBuf);
            char scriptBuf[PATH_MAX];
            snprintf(scriptBuf, sizeof(scriptBuf), "%s/launcher.sh", dir);
            char **newArgv = calloc((size_t)argc + 1, sizeof(char *));
            int out = 0;
            newArgv[out++] = scriptBuf;
            for (int i = 1; i < argc; i++) {
                if (strncmp(argv[i], "-psn_", 5) != 0) newArgv[out++] = (char *)argv[i];
            }
            newArgv[out] = NULL;
            execv(scriptBuf, newArgv);
        }
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        /* Accessory policy prevents a second empty Dock icon while keeping LaunchServices openFiles: active. */
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        SELauncherDelegate *delegate = [[SELauncherDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
