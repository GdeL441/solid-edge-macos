/* A box over the 3D view shows at once (docs/ui-idle.md). Included by memdc_gl.c and tests/ui_hole_test.c.
 *
 * WineMetalGL draws the 3D view in a Metal layer above everything else in the window, and cuts a hole into it for each
 * child window. A hole with a new position or size waits 250 ms (HOLE_DELAY_MS in its unix_window.m), so the box to type a
 * size stays invisible that long after it opened, and again each time it moves or grows. The wait is
 * dispatch_after(dispatch_time(now, 250 ms)) in winemetalgl.so, which reaches dispatch_time through a pointer in its data.
 * This redirects that pointer, in memory, to a few instructions that shorten a wait of exactly 250 ms and leave any other
 * alone. If the library looks different, nothing happens. */
#ifndef UI_HOLE_H
#define UI_HOLE_H

#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UI_HOLE_BACKEND_MS 250
#define UI_HOLE_MS         15           /* a frame, for the box to paint itself first */
#define UI_HOLE_TRIES      200

static struct
{
    int ms;                             /* UI_HOLE_BACKEND_MS: leave it as it is */
    BOOL log;
    volatile LONG state;                /* 0 to do, 1 being done, 2 finished */
    int tries;
} ui_hole = { UI_HOLE_MS };

struct ui_macho_header { uint32_t magic, cpu, sub, type, ncmds, cmds_size, flags, reserved; };
struct ui_macho_segment
{
    uint32_t cmd, size; char name[16]; uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t maxprot, initprot, nsects, flags;
};
struct ui_macho_section
{
    char name[16], segment[16]; uint64_t addr, size; uint32_t offset, align, reloff, nreloc, flags, first, stub, reserved;
};
struct ui_macho_symtab { uint32_t cmd, size, symoff, nsyms, stroff, strsize; };
struct ui_macho_dysymtab { uint32_t cmd, size, skip[12], indirectoff, nindirect; };
struct ui_macho_symbol { uint32_t name; uint8_t type, sect; uint16_t desc; uint64_t value; };

/* The writable pointer through which a loaded Mach-O library calls `symbol`, or NULL. */
static void **ui_macho_slot(BYTE *base, const char *symbol, uint64_t *image_size)
{
    struct ui_macho_header *h = (void *)base;
    struct ui_macho_section *sect = NULL;
    struct ui_macho_symtab *st = NULL;
    struct ui_macho_dysymtab *dy = NULL;
    struct ui_macho_symbol *syms;
    uint64_t text = 0, link_addr = 0, link_off = 0, link_size = 0, end = 0;
    uint32_t i, k, *indirect, pos = sizeof(*h);
    BYTE *link;

    if (h->magic != 0xfeedfacf || h->cpu != 0x01000007 || h->cmds_size > 0x4000) return NULL;
    for (i = 0; i < h->ncmds && pos + 8 <= sizeof(*h) + h->cmds_size; i++)
    {
        uint32_t *cmd = (uint32_t *)(base + pos);
        if (cmd[1] < 8) return NULL;
        if (cmd[0] == 0x19)
        {
            struct ui_macho_segment *seg = (void *)cmd;
            struct ui_macho_section *s = (void *)(seg + 1);
            if (seg->vmaddr + seg->vmsize > end) end = seg->vmaddr + seg->vmsize;
            if (!strcmp(seg->name, "__TEXT")) text = seg->vmaddr;
            if (!strcmp(seg->name, "__LINKEDIT"))
            { link_addr = seg->vmaddr; link_off = seg->fileoff; link_size = seg->filesize; }
            if (!strcmp(seg->name, "__DATA") && (seg->initprot & 2))
                for (k = 0; k < seg->nsects; k++)
                    if (!strncmp(s[k].name, "__la_symbol_ptr", 16)) sect = &s[k];
        }
        else if (cmd[0] == 0x2) st = (void *)cmd;
        else if (cmd[0] == 0xb) dy = (void *)cmd;
        pos += cmd[1];
    }
    if (!sect || !st || !dy || !link_addr || st->symoff < link_off || st->stroff < link_off || dy->indirectoff < link_off ||
        st->symoff - link_off + st->nsyms * 16ull > link_size || (uint64_t)st->stroff - link_off + st->strsize > link_size ||
        dy->indirectoff - link_off + dy->nindirect * 4ull > link_size || sect->first + sect->size / 8 > dy->nindirect)
        return NULL;
    link = base + (link_addr - text) - link_off;
    syms = (void *)(link + st->symoff);
    indirect = (void *)(link + dy->indirectoff);
    for (i = 0; i < sect->size / 8; i++)
    {
        uint32_t n = indirect[sect->first + i];
        if (n >= st->nsyms || syms[n].name >= st->strsize) continue;
        if (strcmp((char *)link + st->stroff + syms[n].name, symbol)) continue;
        *image_size = end - text;
        return (void **)(base + (sect->addr - text)) + i;
    }
    return NULL;
}

/* called like dispatch_time(when, delta) on macOS: delta in rsi */
static BYTE *ui_hole_stub(void *target, int ms)
{
    static const BYTE code[] = { 0x48, 0x81, 0xfe, 0, 0, 0, 0,          /* cmp rsi, 250 ms */
                                 0x75, 0x05, 0xbe, 0, 0, 0, 0,          /* jne +5; mov esi, ms */
                                 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,    /* mov rax, target */
                                 0xff, 0xe0 };                          /* jmp rax */
    int32_t from = UI_HOLE_BACKEND_MS * 1000000, to = ms * 1000000;
    BYTE *p = VirtualAlloc(NULL, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!p) return NULL;
    memcpy(p, code, sizeof(code));
    memcpy(p + 3, &from, 4);
    memcpy(p + 10, &to, 4);
    memcpy(p + 16, &target, 8);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof(code));
    return p;
}

/* funcs: anything in the loaded library. FALSE: ask again later */
static BOOL ui_hole_patch(BYTE *funcs)
{
    BYTE *base = (BYTE *)((ULONG_PTR)funcs & ~(ULONG_PTR)0xfff), *stub;
    uint64_t size = 0;
    void **slot;
    int i;

    for (i = 0; i < 1024 && *(uint32_t *)base != 0xfeedfacf; i++) base -= 0x1000;
    if (*(uint32_t *)base != 0xfeedfacf || !(slot = ui_macho_slot(base, "_dispatch_time", &size))) return TRUE;
    /* not looked up yet: the first call would undo the change */
    if ((BYTE *)*slot >= base && (BYTE *)*slot < base + size) return FALSE;
    if (!(stub = ui_hole_stub(*slot, ui_hole.ms))) return TRUE;
    InterlockedExchangePointer(slot, stub);
    if (ui_hole.log) fprintf(stderr, "ui   boxes over the 3D view show after %d ms instead of %d\n", ui_hole.ms, UI_HOLE_BACKEND_MS);
    return TRUE;
}

static void ui_hole_try(void)
{
    typedef LONG (WINAPI *query_fn)(HANDLE, const void *, int, void *, SIZE_T, SIZE_T *);
    HMODULE mod;
    query_fn query;
    void *funcs = NULL;
    BOOL done = FALSE;

    if (ui_hole.state || InterlockedCompareExchange(&ui_hole.state, 1, 0)) return;
    if (ui_hole.ms < 0 || ui_hole.ms >= UI_HOLE_BACKEND_MS || ui_hole.tries++ >= UI_HOLE_TRIES) done = TRUE;
    else if ((mod = GetModuleHandleW(L"winemetalgl.dll")) &&
             (query = (query_fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryVirtualMemory")))
    {
        /* 1000, MemoryWineUnixFuncs: the function table in the module's Unix library, as winemetalgl.dll asks for it too */
        if (query(GetCurrentProcess(), mod, 1000, &funcs, sizeof(funcs), NULL) || !funcs) done = TRUE;
        else done = ui_hole_patch(funcs);
    }
    InterlockedExchange(&ui_hole.state, done ? 2 : 0);
}

#endif
