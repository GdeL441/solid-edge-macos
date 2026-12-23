/* MEMDC_GL_PROFILE=1: where does the UI thread spend its time? Off by default; start it with ./start.sh --profile.
 *
 * A helper thread stops the UI thread every few milliseconds while it is working and notes its call stack. Every half
 * minute (or when things go quiet) the sums go to start.log as "memdc_gl profile" lines:
 *   machine  how fast the UI thread really runs (a performance core does about 4 GHz, an efficiency core well under 3)
 *            and what one wineserver round trip costs
 *   message  time per kind of window message
 *   api      time per system function, called directly by Solid Edge code
 *   self     time per function that was executing
 *   total    time per Solid Edge function including everything it called
 * Used by memdc_gl.c only. */
#ifndef UI_PROFILE_H
#define UI_PROFILE_H

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PROF_SNAP = 192 * 1024, PROF_PAD = 1024 * 1024, PROF_FRAMES = 96, PROF_SLOTS = 8192, PROF_MODS = 512 };

struct prof_mod { const BYTE *base; DWORD size; char name[40]; BOOL sys; };
struct prof_sum { ULONG64 a, b; DWORD n; };          /* a: code address, b: second code address or 0 */
struct prof_msg { UINT msg; DWORD n; LONG64 total, worst; char cls[40]; };

static struct
{
    BOOL on;
    DWORD tid;
    const BYTE *stack_base;
    LONG64 freq;
    volatile LONG64 stamp;                           /* last sign of life, in QueryPerformanceCounter ticks */
    volatile LONG depth;                             /* nested DispatchMessage calls */
    CRITICAL_SECTION cs;                             /* guards msg[] and the machine numbers */
    struct prof_msg msg[256];
    double ghz_sum, ghz_min, trip_sum, trip_min;
    DWORD ghz_n;
    LONG64 checked;
    struct prof_mod mod[PROF_MODS];
    int n_mod;
    struct prof_sum self[PROF_SLOTS], api[PROF_SLOTS], total[PROF_SLOTS];
    DWORD samples, waiting;
} prof;

static LONG64 prof_now(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

/* 16384 multiplications that each need the previous result take 3 clock cycles each, on Intel and on every Apple core
 * (Rosetta turns each into one instruction). */
static double prof_ghz(void)
{
    ULONG64 x = 3;
    int n = 1024;
    LONG64 t = prof_now();
    __asm__ volatile("1:\n\t"
                     ".rept 16\n\t"
                     "imulq %0, %0\n\t"
                     ".endr\n\t"
                     "decl %1\n\t"
                     "jnz 1b"
                     : "+r"(x), "+r"(n) : : "cc");
    t = prof_now() - t;
    return t > 0 ? 3 * 16384.0 * prof.freq / t / 1e9 : 0;
}

/* On the UI thread, right after a message that kept it busy long enough for the core to be up to speed. */
static void prof_machine(HWND hwnd)
{
    LONG64 now = prof_now(), t;
    double ghz, trip;
    int i;

    if (prof.checked && now - prof.checked < prof.freq / 2) return;
    prof.checked = now;
    ghz = max(prof_ghz(), prof_ghz());
    if (!IsWindow(hwnd)) return;
    t = prof_now();
    for (i = 0; i < 8; i++) GetPropW(hwnd, L"memdc_gl.profile");   /* one request each */
    trip = (prof_now() - t) * 1e6 / prof.freq / 8;
    EnterCriticalSection(&prof.cs);
    if (!prof.ghz_n || ghz < prof.ghz_min) prof.ghz_min = ghz;
    if (!prof.ghz_n || trip < prof.trip_min) prof.trip_min = trip;
    prof.ghz_sum += ghz;
    prof.trip_sum += trip;
    prof.ghz_n++;
    LeaveCriticalSection(&prof.cs);
}

static const struct prof_mod *prof_find_mod(ULONG64 addr)
{
    struct prof_mod *m;
    char path[MAX_PATH] = "?", *name;
    HMODULE h = NULL;
    size_t len;
    int i;

    for (i = 0; i < prof.n_mod; i++)
        if (addr - (ULONG64)prof.mod[i].base < prof.mod[i].size) return &prof.mod[i];
    if (prof.n_mod == PROF_MODS) return NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (const WCHAR *)addr, &h) || !h) return NULL;
    m = &prof.mod[prof.n_mod++];
    m->base = (const BYTE *)h;
    m->size = ((IMAGE_NT_HEADERS *)(m->base + ((IMAGE_DOS_HEADER *)m->base)->e_lfanew))->OptionalHeader.SizeOfImage;
    len = GetModuleFileNameA(h, path, sizeof(path));
    name = strrchr(path, '\\');
    snprintf(m->name, sizeof(m->name), "%s", name ? name + 1 : path);
    m->sys = len > 11 && (!_strnicmp(path + 2, "\\windows\\", 9));
    return m;
}

/* The exported function at or before addr, e.g. NtUserSetWindowPos. NULL if there is none. */
static const char *prof_export(const struct prof_mod *m, ULONG64 addr, DWORD *off)
{
    IMAGE_DATA_DIRECTORY *dd = &((IMAGE_NT_HEADERS *)(m->base + ((IMAGE_DOS_HEADER *)m->base)->e_lfanew))
                                    ->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const IMAGE_EXPORT_DIRECTORY *exp = (const IMAGE_EXPORT_DIRECTORY *)(m->base + dd->VirtualAddress);
    DWORD rva = (DWORD)(addr - (ULONG64)m->base), best = 0, i;
    const char *name = NULL;
    const DWORD *fn, *names;
    const WORD *ord;

    if (!dd->VirtualAddress || !dd->Size) return NULL;
    fn = (const DWORD *)(m->base + exp->AddressOfFunctions);
    names = (const DWORD *)(m->base + exp->AddressOfNames);
    ord = (const WORD *)(m->base + exp->AddressOfNameOrdinals);
    for (i = 0; i < exp->NumberOfNames; i++)
    {
        DWORD f = fn[ord[i]];
        if (f > rva || f <= best || (f >= dd->VirtualAddress && f < dd->VirtualAddress + dd->Size)) continue;
        best = f;
        name = (const char *)(m->base + names[i]);
    }
    *off = rva - best;
    return name;
}

static void prof_name(ULONG64 addr, char *out, size_t size)
{
    const struct prof_mod *m = prof_find_mod(addr);
    const char *name;
    DWORD off = 0;

    if (!m) { snprintf(out, size, "%#llx", (unsigned long long)addr); return; }
    name = prof_export(m, addr, &off);
    /* Solid Edge exports few of its functions, so the nearest name says little unless it is this very function */
    if (name && (m->sys ? off < 0x4000 : off == 0))
    {
        if (off) snprintf(out, size, "%s!%.90s+0x%lx", m->name, name, (unsigned long)off);
        else snprintf(out, size, "%s!%.90s", m->name, name);
    }
    else snprintf(out, size, "%s+0x%llx", m->name, (unsigned long long)(addr - (ULONG64)m->base));
}

static void prof_add(struct prof_sum *tab, ULONG64 a, ULONG64 b)
{
    DWORD i = (DWORD)((a * 0x9e3779b97f4a7c15ull ^ b * 0xc2b2ae3d27d4eb4full) >> 40) % PROF_SLOTS, k;
    for (k = 0; k < 64; k++, i = (i + 1) % PROF_SLOTS)
    {
        if (!tab[i].n) { tab[i].a = a; tab[i].b = b; }
        if (tab[i].a == a && tab[i].b == b) { tab[i].n++; return; }
    }
}

/* Adds one stack. snap is a copy of the UI thread's stack from ctx->Rsp on. FALSE if the thread was only waiting. */
static BOOL prof_stack(CONTEXT *ctx, const BYTE *snap, size_t size)
{
    static const char *const waits[] = { "NtUserGetMessage", "NtUserWaitMessage", "NtUserMsgWaitForMultipleObjectsEx" };
    static ULONG64 wait_at[ARRAYSIZE(waits)];
    ULONG64 lo = ctx->Rsp, delta = (ULONG64)snap - lo, img, fn[PROF_FRAMES], leaf = 0, last_sys = 0;
    BOOL caller_done = FALSE;
    int i, k, n;

    if (!wait_at[0])
    {
        HMODULE win32u = GetModuleHandleW(L"win32u.dll");
        for (i = 0; i < (int)ARRAYSIZE(waits); i++)
            wait_at[i] = win32u ? (ULONG64)GetProcAddress(win32u, waits[i]) : 0;
    }
    for (i = 0; i < (int)ARRAYSIZE(waits); i++)
        if (wait_at[i] && ctx->Rip - wait_at[i] < 32) return FALSE;

    for (n = 0; n < PROF_FRAMES && ctx->Rip; n++)
    {
        ULONG64 *regs[] = { &ctx->Rsp, &ctx->Rbp, &ctx->Rbx, &ctx->Rsi, &ctx->Rdi,
                            &ctx->R12, &ctx->R13, &ctx->R14, &ctx->R15 };
        const struct prof_mod *m = prof_find_mod(ctx->Rip);
        RUNTIME_FUNCTION *rf;
        ULONG64 frame;
        void *data;

        for (i = 0; i < (int)ARRAYSIZE(regs); i++)
            if (*regs[i] - lo < size) *regs[i] += delta;   /* the copied stack points into the original one */
        if (ctx->Rsp - (ULONG64)snap > size - 8) break;
        rf = RtlLookupFunctionEntry(ctx->Rip, &img, NULL);
        fn[n] = rf ? img + rf->BeginAddress : ctx->Rip;
        if (!n) prof_add(prof.self, leaf = m && m->sys ? ctx->Rip & ~15ull : fn[0], 0);
        if (m && !m->sys)
        {
            if (!caller_done) prof_add(prof.api, fn[n], last_sys);
            caller_done = TRUE;
            for (k = 0; k < n && fn[k] != fn[n]; k++) ;
            if (k == n) prof_add(prof.total, fn[n], 0);
        }
        else if (!caller_done) last_sys = fn[n];
        if (rf)
        {
            i = ((const BYTE *)(img + rf->UnwindData))[3] & 15;
            if (i && (&ctx->Rax)[i] - (ULONG64)snap >= size) break;   /* unwound through a register that is off the copy */
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, img, ctx->Rip, rf, ctx, &data, &frame, NULL);
        }
        else
        {
            ctx->Rip = *(ULONG64 *)ctx->Rsp;
            ctx->Rsp += 8;
        }
    }
    return TRUE;
}

static int prof_cmp(const void *a, const void *b)
{
    DWORD x = ((const struct prof_sum *)a)->n, y = ((const struct prof_sum *)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}

static int prof_cmp_msg(const void *a, const void *b)
{
    LONG64 x = ((const struct prof_msg *)a)->total, y = ((const struct prof_msg *)b)->total;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void prof_print(const char *what, struct prof_sum *tab, int lines, DWORD samples)
{
    char a[160], b[160];
    int i;
    qsort(tab, PROF_SLOTS, sizeof(*tab), prof_cmp);
    for (i = 0; i < lines && tab[i].n >= 2; i++)
    {
        prof_name(tab[i].a, a, sizeof(a));
        if (tab[i].b) prof_name(tab[i].b, b, sizeof(b));
        fprintf(stderr, "memdc_gl profile: %-5s %5.1f%% %s%s%s\n", what, tab[i].n * 100.0 / samples, a,
                tab[i].b ? " -> " : "", tab[i].b ? b : "");
    }
    memset(tab, 0, PROF_SLOTS * sizeof(*tab));
}

static void prof_dump(double seconds)
{
    struct prof_msg msg[ARRAYSIZE(prof.msg)];
    double ghz = 0, ghz_min, trip = 0, trip_min;
    DWORD n;
    int i;

    EnterCriticalSection(&prof.cs);
    memcpy(msg, prof.msg, sizeof(msg));
    memset(prof.msg, 0, sizeof(prof.msg));
    n = prof.ghz_n;
    if (n) { ghz = prof.ghz_sum / n; trip = prof.trip_sum / n; }
    ghz_min = prof.ghz_min;
    trip_min = prof.trip_min;
    prof.ghz_sum = prof.trip_sum = prof.ghz_n = 0;
    LeaveCriticalSection(&prof.cs);

    fprintf(stderr, "memdc_gl profile: ---- %.1f s, UI thread working in %lu of %lu samples\n", seconds,
            (unsigned long)prof.samples, (unsigned long)(prof.samples + prof.waiting));
    if (n)
        fprintf(stderr, "memdc_gl profile: machine UI thread runs at %.2f GHz (slowest check %.2f), one wineserver round trip "
                "%.1f us (best %.1f), %lu checks\n", ghz, ghz_min, trip, trip_min, (unsigned long)n);
    qsort(msg, ARRAYSIZE(msg), sizeof(msg[0]), prof_cmp_msg);
    for (i = 0; i < 12 && msg[i].n; i++)
    {
        fprintf(stderr, "memdc_gl profile: message %#06x %-40s %5lu times, %8.1f ms, longest %.1f ms\n", msg[i].msg, msg[i].cls,
                (unsigned long)msg[i].n, msg[i].total * 1e3 / prof.freq, msg[i].worst * 1e3 / prof.freq);
    }
    if (prof.samples)
    {
        prof_print("api", prof.api, 25, prof.samples);
        prof_print("self", prof.self, 20, prof.samples);
        prof_print("total", prof.total, 40, prof.samples);
    }
    prof.samples = prof.waiting = 0;
    fflush(stderr);
}

static DWORD WINAPI prof_thread(void *arg)
{
    HANDLE ui = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, prof.tid);
    BYTE *snap = VirtualAlloc(NULL, PROF_SNAP + PROF_PAD, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    LONG64 since = prof_now(), now;
    (void)arg;

    if (!ui || !snap) return 0;
    for (;;)
    {
        static CONTEXT ctx;
        size_t size = 0;
        BOOL quiet;

        now = prof_now();
        quiet = !prof.depth && now - prof.stamp > prof.freq / 4;
        if (now - since > 30 * prof.freq || (quiet && prof.samples > 500 && now - prof.stamp > 2 * prof.freq))
        {
            if (prof.samples > 20) prof_dump((double)(now - since) / prof.freq);
            since = prof_now();
        }
        Sleep(quiet ? 20 : 4);
        if (quiet) continue;   /* leave an idle thread alone */
        if (SuspendThread(ui) == (DWORD)-1) continue;
        /* Only copy while it is suspended: it may hold the heap or loader lock. */
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(ui, &ctx) && ctx.Rsp < (ULONG64)prof.stack_base)
        {
            size = min((size_t)((ULONG64)prof.stack_base - ctx.Rsp), (size_t)PROF_SNAP);
            memcpy(snap, (const void *)ctx.Rsp, size);
        }
        ResumeThread(ui);
        if (!size) continue;
        /* The unwinder pops a truncated stack until it runs off its end: let it find zeros there. */
        memset(snap + size, 0, 4096);
        if (prof_stack(&ctx, snap, size)) prof.samples++;
        else prof.waiting++;
    }
}

static void prof_start(void)
{
    MEMORY_BASIC_INFORMATION mbi = { 0 };
    LARGE_INTEGER f;
    HANDLE t;

    if (prof.tid || !VirtualQuery(&mbi, &mbi, sizeof(mbi))) return;
    QueryPerformanceFrequency(&f);
    prof.freq = f.QuadPart;
    prof.tid = GetCurrentThreadId();
    prof.stack_base = (const BYTE *)mbi.BaseAddress + mbi.RegionSize;
    prof.stamp = prof_now();
    InitializeCriticalSection(&prof.cs);
    if ((t = CreateThread(NULL, 0, prof_thread, NULL, 0, NULL))) CloseHandle(t);
}

static LONG64 prof_enter(void)
{
    if (!prof.on) return 0;
    if (!prof.tid) prof_start();
    if (GetCurrentThreadId() != prof.tid) return 0;
    prof.stamp = prof_now();
    InterlockedIncrement(&prof.depth);
    return prof.stamp;
}

static void prof_leave(LONG64 t0, const MSG *msg)
{
    char cls[40] = "(short ones)";
    LONG64 now, dt;
    int i, k;

    if (!t0) return;
    now = prof_now();
    dt = now - t0;
    prof.stamp = now;
    if (InterlockedDecrement(&prof.depth) || !msg) return;
    if (dt * 500 > prof.freq && !GetClassNameA(msg->hwnd, cls, sizeof(cls))) strcpy(cls, "(closed window)");   /* > 2 ms */
    EnterCriticalSection(&prof.cs);
    i = msg->message * 31 & (ARRAYSIZE(prof.msg) - 1);
    for (k = 0; k < 32; k++, i = (i + 1) & (ARRAYSIZE(prof.msg) - 1))
    {
        struct prof_msg *m = &prof.msg[i];
        if (m->n && (m->msg != msg->message || strcmp(m->cls, cls))) continue;
        m->msg = msg->message;
        strcpy(m->cls, cls);
        m->n++;
        m->total += dt;
        if (dt > m->worst) m->worst = dt;
        break;
    }
    LeaveCriticalSection(&prof.cs);
    if (dt * 200 > prof.freq) prof_machine(msg->hwnd);   /* > 5 ms */
}

#endif
