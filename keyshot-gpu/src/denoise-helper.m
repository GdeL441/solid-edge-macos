/* ksgpu-denoise: Intel's Open Image Denoise on the Mac's GPU, in a process of its own because the library is arm64 and KeyShot's
 * side is x86_64. Requests come in on stdin, answers go out on stdout, pictures are in the shared memory on descriptor 3.
 * It ends when stdin closes, so also when KeyShot is gone. */
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include <OpenImageDenoise/oidn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "denoise.h"

static bool all(int fd, void *p, size_t n, bool in) {
    char *c = p;
    while (n) {
        ssize_t k = in ? read(fd, c, n) : write(fd, c, n);
        if (k <= 0) return false;
        c += k;
        n -= k;
    }
    return true;
}

static bool progress(void *p, double n) {
    struct dn_control *c = p;
    c->progress = n * 1000;
    return !c->cancel;
}

int main(void) {
    @autoreleasepool {
        int out = dup(1);
        dup2(2, 1);  // nothing but answers goes to the pipe
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [dev newCommandQueue];
        OIDNDevice d = dev ? oidnNewMetalDevice(&q, 1) : NULL;
        const char *why = NULL;
        struct dn_reply r = { 0 };
        if (d) oidnCommitDevice(d);
        if (!d || oidnGetDeviceError(d, &why)) {
            r.error = 1;
            snprintf(r.text, sizeof r.text, "%s", why ? why : "no Metal device");
            all(out, &r, sizeof r, false);
            return 1;
        }
        snprintf(r.text, sizeof r.text, "Open Image Denoise %d.%d.%d, %s", OIDN_VERSION_MAJOR, OIDN_VERSION_MINOR,
            OIDN_VERSION_PATCH, dev.name.UTF8String);
        if (!all(out, &r, sizeof r, false)) return 1;
        struct dn_request a, last = { 0 };
        void *mem = NULL;
        size_t size = 0;
        OIDNBuffer buf = NULL;
        OIDNFilter f = NULL;
        id<MTLBuffer> mb = nil;
        while (all(0, &a, sizeof a, true)) {
            @autoreleasepool {
                double t = CFAbsoluteTimeGetCurrent();
                r = (struct dn_reply){ 0 };
                struct stat st;
                fstat(3, &st);
                if ((size_t)st.st_size != size) {
                    if (f) oidnReleaseFilter(f);
                    f = NULL;
                    if (buf) oidnReleaseBuffer(buf);
                    buf = NULL;
                    mb = nil;
                    if (mem) munmap(mem, size);
                    size = st.st_size;
                    mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, 3, 0);
                    mb = mem == MAP_FAILED ? nil
                                           : [dev newBufferWithBytesNoCopy:mem
                                                                    length:size
                                                                   options:MTLResourceStorageModeShared
                                                               deallocator:nil];
                    if (mb) buf = oidnNewSharedBufferFromMetal(d, mb);
                }
                size_t n = (size_t)a.w * a.h * 16;
                if (!buf || n * 4 + DN_CONTROL > size) {
                    r.error = 1;
                    strcpy(r.text, "no shared memory");
                    if (!all(out, &r, sizeof r, false)) return 0;
                    continue;
                }
                if (!f || memcmp(&a, &last, sizeof a)) {
                    if (f) oidnReleaseFilter(f);
                    f = oidnNewFilter(d, "RT");
                    oidnSetFilterBool(f, "hdr", true);
                    oidnSetFilterInt(f, "quality", a.quality);
                    oidnSetFilterImage(f, "color", buf, OIDN_FORMAT_FLOAT3, a.w, a.h, 0, 16, 0);
                    oidnSetFilterImage(f, "output", buf, OIDN_FORMAT_FLOAT3, a.w, a.h, n * 3, 16, 0);
                    if (a.albedo) oidnSetFilterImage(f, "albedo", buf, OIDN_FORMAT_FLOAT3, a.w, a.h, n, 16, 0);
                    if (a.normal) oidnSetFilterImage(f, "normal", buf, OIDN_FORMAT_FLOAT3, a.w, a.h, n * 2, 12, 0);
                    oidnSetFilterBool(f, "cleanAux", a.clean);
                    oidnSetFilterProgressMonitorFunction(f, progress, (char *)mem + size - DN_CONTROL);
                    oidnCommitFilter(f);
                    last = a;
                }
                oidnExecuteFilter(f);
                OIDNError e = oidnGetDeviceError(d, &why);
                if (e) {
                    r.error = e == OIDN_ERROR_CANCELLED ? DN_CANCELLED : DN_FAILED;
                    snprintf(r.text, sizeof r.text, "%s", why ? why : "failed");
                }
                r.ms = (CFAbsoluteTimeGetCurrent() - t) * 1000;
                if (!all(out, &r, sizeof r, false)) return 0;
            }
        }
        return 0;
    }
}
