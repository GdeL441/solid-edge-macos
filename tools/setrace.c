/* Mini-tracer for Edge.exe: int3 breakpoints + Vectored Exception Handler, logging to a file.
 * Control file C:\setrace\cmd.txt (deleted after reading), one directive per line:
 *   bp <module> <0xRVA|export> [max=N] [bt=N] [stk=N] [str=1] [vt=OFF] [rcx=X] [rdx=X] [r8=X] [r9=X] [label=TEXT]
 *        max = disable after N hits, bt = call stack with N frames, stk = print stack arguments 5..N,
 *        str = show registers/arguments as string if readable, vt = target of (*(rcx))[OFF] (virtual method),
 *        rcx/rdx/r8/r9 = log only when register equals this hex value. Multiple bp on the same address are allowed.
 *   clear                    remove all breakpoints
 *   mark <text>              write a marker into the log
 * Log: C:\setrace\log.txt (time, thread, hit, rax/rcx/rdx/r8/r9, return address as module+RVA).
 * Build:  x86_64-w64-mingw32-gcc -shared -O2 -o setrace.dll setrace.c   (no libgcc, KERNEL32 + UCRT only)
 * Load:   copy DLL to prefix/drive_c/setrace/, then
 *         wine mcp/capture/secapture-inject.exe 'C:\setrace\setrace.dll'
 * Choose a new filename after any change (a loaded DLL cannot be replaced).
 * Breakpoints: int3 + single-step (Trap Flag) for re-arming; works under Wine/Rosetta.
 * See docs/close-sketch.md.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXBP 256
typedef struct {
    BYTE *addr; BYTE orig; int active; int hits; int max; int bt; int stk; int str; int vt;
    int has_cond[4]; ULONG64 cond[4];
    char label[300];
} BP;
static BP bps[MAXBP];
static int nbp;
static CRITICAL_SECTION cs;
static FILE *logf;
static DWORD tlsi;
#define PENDING_GET() ((BP *)TlsGetValue(tlsi))
#define PENDING_SET(x) TlsSetValue(tlsi,(x))

static void log_write(const char *fmt, ...)
{
    va_list a; va_start(a, fmt);
    EnterCriticalSection(&cs);
    if (logf) { vfprintf(logf, fmt, a); fflush(logf); }
    LeaveCriticalSection(&cs);
    va_end(a);
}

static void modname(ULONG64 a, char *buf, size_t n)
{
    HMODULE m = NULL; char p[MAX_PATH], *b;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) && m) {
        GetModuleFileNameA(m, p, MAX_PATH); b = strrchr(p, '\\');
        snprintf(buf, n, "%s+0x%llx", b ? b + 1 : p, (unsigned long long)(a - (ULONG64)m));
    } else snprintf(buf, n, "%llx", (unsigned long long)a);
}

static void set_bp(BP *b, int on)
{
    DWORD old_prot;
    VirtualProtect(b->addr, 1, PAGE_EXECUTE_READWRITE, &old_prot);
    *b->addr = on ? 0xCC : b->orig;
    VirtualProtect(b->addr, 1, old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), b->addr, 1);
}


static int readable(ULONG64 p)
{
    MEMORY_BASIC_INFORMATION mi;
    if (p < 0x10000 || !VirtualQuery((void *)p, &mi, sizeof mi)) return 0;
    if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    return (ULONG64)mi.BaseAddress + mi.RegionSize - p >= 64;
}
static void show_str(const char *label, ULONG64 p)
{
    char out[200]; int i, n = 0;
    if (!readable(p)) return;
    const unsigned char *a = (const unsigned char *)p;
    if (a[0] >= 32 && a[0] < 127 && a[1] == 0 && a[2] >= 32 && a[2] < 127 && a[3] == 0) {
        const wchar_t *w = (const wchar_t *)p;
        for (i = 0; i < 120 && w[i]; i++) out[n++] = (w[i] >= 32 && w[i] < 127) ? (char)w[i] : '?';
    } else if (a[0] >= 32 && a[0] < 127) {
        for (i = 0; i < 120 && a[i]; i++) out[n++] = (a[i] >= 32 && a[i] < 127) ? (char)a[i] : '?';
    } else return;
    out[n] = 0;
    log_write("      %s -> \"%s\"\n", label, out);
}

static void backtrace(CONTEXT *c0, int depth)
{
    CONTEXT c = *c0; int i;
    for (i = 0; i < depth; i++) {
        ULONG64 base = 0; PVOID hd; ULONG64 ef; char nm[160];
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
        if (!f) { c.Rip = *(ULONG64 *)c.Rsp; c.Rsp += 8; }
        else RtlVirtualUnwind(0, base, c.Rip, f, &c, &hd, &ef, NULL);
        if (!c.Rip) break;
        modname(c.Rip, nm, sizeof nm);
        log_write("    #%d %s\n", i + 1, nm);
    }
}

static LONG CALLBACK veh(EXCEPTION_POINTERS *e)
{
    DWORD code = e->ExceptionRecord->ExceptionCode;
    CONTEXT *c = e->ContextRecord;
    int i;
    if (code == EXCEPTION_BREAKPOINT) {
        BYTE *a = (BYTE *)e->ExceptionRecord->ExceptionAddress, *hit = NULL;
        BP *first = NULL; int keep = 0;
        for (i = 0; i < nbp; i++) {
            BP *b = &bps[i];
            if (!b->active) continue;
            if (!hit) { if (b->addr == a || b->addr == (BYTE *)c->Rip - 1 || b->addr == (BYTE *)c->Rip) hit = b->addr; else continue; }
            if (b->addr != hit) continue;
            if (!first) first = b;
            ULONG64 r[4] = { c->Rcx, c->Rdx, c->R8, c->R9 };
            int ok = 1, k;
            for (k = 0; k < 4; k++) if (b->has_cond[k] && r[k] != b->cond[k]) ok = 0;
            if (ok) {
                char ret[160]; LARGE_INTEGER t, fq;
                QueryPerformanceCounter(&t); QueryPerformanceFrequency(&fq);
                modname(*(ULONG64 *)c->Rsp, ret, sizeof ret);
                b->hits++;
                log_write("%.3f t%04lx %s #%d rax=%llx rcx=%llx rdx=%llx r8=%llx r9=%llx ret=%s\n",
                        (double)t.QuadPart / fq.QuadPart, GetCurrentThreadId(), b->label, b->hits,
                        c->Rax, c->Rcx, c->Rdx, c->R8, c->R9, ret);
                if (b->str) { show_str("rcx", c->Rcx); show_str("rdx", c->Rdx); show_str("r8", c->R8); show_str("r9", c->R9); }
                if (b->stk) { int q; char nm[16]; ULONG64 *sp = (ULONG64 *)c->Rsp;
                    for (q = 5; q <= b->stk; q++) { log_write("      arg%d=%llx\n", q, sp[q]); snprintf(nm, sizeof nm, "arg%d", q); if (b->str) show_str(nm, sp[q]); } }
                if (b->vt && readable(c->Rcx) && readable(*(ULONG64 *)c->Rcx)) {
                    char nm[160], nv[160]; ULONG64 vtab = *(ULONG64 *)c->Rcx;
                    modname(vtab, nv, sizeof nv); modname(*(ULONG64 *)(vtab + b->vt - 1), nm, sizeof nm);
                    log_write("      vtbl=%s  [+0x%x]=%s\n", nv, b->vt - 1, nm);
                }
                if (b->bt) backtrace(c, b->bt);
                if (b->max && b->hits >= b->max) { b->active = 0; log_write("  (%s disabled)\n", b->label); }
            }
            if (b->active) keep = 1;
        }
        if (first) {
            c->Rip = (ULONG64)hit;
            set_bp(first, 0);
            if (keep) { PENDING_SET(first); c->EFlags |= 0x100; }
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    } else if (code == EXCEPTION_SINGLE_STEP && PENDING_GET()) {
        BP *b = PENDING_GET(); PENDING_SET(NULL);
        for (i = 0; i < nbp; i++) if (bps[i].active && bps[i].addr == b->addr) { set_bp(b, 1); break; }
        c->EFlags &= ~0x100;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void handle_cmd(char *z)
{
    char mod[128], target[128]; int n = 0;
    if (!strncmp(z, "clear", 5)) {
        int i; for (i = 0; i < nbp; i++) if (bps[i].active) { bps[i].active = 0; set_bp(&bps[i], 0); }
        nbp = 0; log_write("== clear\n"); return;
    }
    if (!strncmp(z, "mark", 4)) { log_write("== MARK %s", z + 4); return; }
    if (sscanf(z, "bp %127s %127s%n", mod, target, &n) == 2 && nbp < MAXBP) {
        HMODULE m = GetModuleHandleA(mod); BYTE *a = NULL; BP *b = &bps[nbp];
        char *rest = z + n, *tok;
        if (!m) m = LoadLibraryExA(mod, NULL, 0);
        if (!m) { log_write("!! module %s missing\n", mod); return; }
        if (target[0] == '0' && target[1] == 'x') a = (BYTE *)m + strtoull(target, NULL, 16);
        else a = (BYTE *)GetProcAddress(m, target);
        if (!a) { log_write("!! %s!%s missing\n", mod, target); return; }
        memset(b, 0, sizeof *b);
        b->addr = a; b->orig = *a;
        snprintf(b->label, sizeof b->label, "%s!%s", mod, target);
        for (tok = strtok(rest, " \t\r\n"); tok; tok = strtok(NULL, " \t\r\n")) {
            if (!strncmp(tok, "max=", 4)) b->max = atoi(tok + 4);
            else if (!strncmp(tok, "bt=", 3)) b->bt = atoi(tok + 3);
            else if (!strncmp(tok, "stk=", 4)) b->stk = atoi(tok + 4);
            else if (!strncmp(tok, "str=", 4)) b->str = atoi(tok + 4);
            else if (!strncmp(tok, "vt=", 3)) b->vt = (int)strtol(tok + 3, NULL, 16) + 1;
            else if (!strncmp(tok, "rcx=", 4)) { b->has_cond[0] = 1; b->cond[0] = strtoull(tok + 4, NULL, 16); }
            else if (!strncmp(tok, "rdx=", 4)) { b->has_cond[1] = 1; b->cond[1] = strtoull(tok + 4, NULL, 16); }
            else if (!strncmp(tok, "r8=", 3)) { b->has_cond[2] = 1; b->cond[2] = strtoull(tok + 3, NULL, 16); }
            else if (!strncmp(tok, "r9=", 3)) { b->has_cond[3] = 1; b->cond[3] = strtoull(tok + 3, NULL, 16); }
            else if (!strncmp(tok, "label=", 6)) snprintf(b->label, sizeof b->label, "%s", tok + 6);
        }
        { int j; for (j = 0; j < nbp; j++) if (bps[j].active && bps[j].addr == a) { b->orig = bps[j].orig; break; } }
        if (b->orig == 0xCC) { log_write("!! %s: already int3\n", b->label); return; }
        b->active = 1; nbp++;
        set_bp(b, 1);
        log_write("== bp %s @%p orig=%02x\n", b->label, a, b->orig);
    }
}

static DWORD WINAPI watcher(LPVOID p)
{
    (void)p;
    for (;;) {
        FILE *f = fopen("C:\\setrace\\cmd.txt", "r");
        if (f) {
            char z[512];
            while (fgets(z, sizeof z, f)) handle_cmd(z);
            fclose(f);
            DeleteFileA("C:\\setrace\\cmd.txt");
        }
        Sleep(100);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        char p[MAX_PATH], *b; HMODULE self;
        GetModuleFileNameA(NULL, p, MAX_PATH); b = strrchr(p, '\\');
        if (_stricmp(b ? b + 1 : p, "Edge.exe")) return TRUE;
        DisableThreadLibraryCalls(inst);
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)DllMain, &self);
        InitializeCriticalSection(&cs); tlsi = TlsAlloc();
        CreateDirectoryA("C:\\setrace", NULL);
        logf = fopen("C:\\setrace\\log.txt", "a");
        log_write("== setrace loaded pid %lu\n", GetCurrentProcessId());
        AddVectoredExceptionHandler(1, veh);
        CloseHandle(CreateThread(NULL, 0, watcher, NULL, 0, NULL));
    }
    return TRUE;
}
