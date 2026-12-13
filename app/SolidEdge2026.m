/*
 * Minimal Cocoa wrapper for Solid Edge 2026.app (CFBundleExecutable = SolidEdge2026).
 * Receives macOS Finder open-document AppleEvents (odoc / application:openFiles:)
 * and forwards the file paths as arguments to Contents/MacOS/launcher.sh.
 */
#import <Cocoa/Cocoa.h>
#include <unistd.h>
#include <limits.h>
#include <libgen.h>
#include <string.h>

@interface SELauncherDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, strong) NSMutableArray<NSString *> *filesToOpen;
@property (nonatomic, assign) BOOL launched;
@end

@implementation SELauncherDelegate

- (instancetype)init {
    if ((self = [super init])) {
        _filesToOpen = [NSMutableArray array];
    }
    return self;
}

- (void)launchScriptAndExit {
    if (self.launched) return;
    self.launched = YES;

    NSString *exePath = [[NSBundle mainBundle] executablePath];
    NSString *macOSDir = [exePath stringByDeletingLastPathComponent];
    NSString *scriptPath = [macOSDir stringByAppendingPathComponent:@"launcher.sh"];

    NSUInteger count = self.filesToOpen.count;
    char **argv = calloc(count + 2, sizeof(char *));
    argv[0] = strdup([scriptPath fileSystemRepresentation]);
    for (NSUInteger i = 0; i < count; i++) {
        argv[i + 1] = strdup([self.filesToOpen[i] fileSystemRepresentation]);
    }
    argv[count + 1] = NULL;

    execv(argv[0], argv);
    /* Fallback only if execv fails */
    _exit(127);
}

- (void)application:(NSApplication *)sender openFiles:(NSArray<NSString *> *)filenames {
    [self.filesToOpen addObjectsFromArray:filenames];
    [sender replyToOpenOrPrint:NSApplicationDelegateReplySuccess];
    if (self.launched) return;
    /* Wait briefly in case multiple AppleEvents arrive together, then exec launcher.sh */
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(launchScriptAndExit) object:nil];
    [self performSelector:@selector(launchScriptAndExit) withObject:nil afterDelay:0.05];
}

- (BOOL)application:(NSApplication *)sender openFile:(NSString *)filename {
    [self application:sender openFiles:@[filename]];
    return YES;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    if (!self.launched) {
        [self performSelector:@selector(launchScriptAndExit) withObject:nil afterDelay:0.08];
    }
}

@end

int main(int argc, const char *argv[]) {
    /* If invoked directly from CLI with arguments, forward immediately without NSApplication overhead. */
    if (argc > 1) {
        char exeBuf[PATH_MAX];
        uint32_t sz = sizeof(exeBuf);
        if (_NSGetExecutablePath(exeBuf, &sz) == 0) {
            char *dir = dirname(exeBuf);
            char scriptBuf[PATH_MAX];
            snprintf(scriptBuf, sizeof(scriptBuf), "%s/launcher.sh", dir);
            char **newArgv = calloc((size_t)argc + 1, sizeof(char *));
            newArgv[0] = scriptBuf;
            for (int i = 1; i < argc; i++) newArgv[i] = (char *)argv[i];
            newArgv[argc] = NULL;
            execv(scriptBuf, newArgv);
        }
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        SELauncherDelegate *delegate = [[SELauncherDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
