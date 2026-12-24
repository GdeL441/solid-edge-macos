/* Tests ui_hole.h with a small Mach-O library built in memory, and, given a file, with a real winemetalgl.so.
 * The code is called the way macOS does it. */
#include "../ui_hole.h"

static int failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static int64_t seen_when, seen_delta;
static int64_t __attribute__((sysv_abi, noinline)) real_time(uint64_t when, int64_t delta)
{ seen_when = when; seen_delta = delta; return 42; }
typedef int64_t (__attribute__((sysv_abi)) *time_fn)(uint64_t, int64_t);

static BYTE *synthetic(void ***slot)
{
    BYTE *b = VirtualAlloc(NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    struct ui_macho_header *h = (void *)b;
    struct ui_macho_segment *seg = (void *)(h + 1);
    struct ui_macho_section *sect;
    struct ui_macho_symtab *st;
    struct ui_macho_dysymtab *dy;
    struct ui_macho_symbol *sym = (void *)(b + 0x3000);

    h->magic = 0xfeedfacf; h->cpu = 0x01000007; h->ncmds = 5;
    seg->cmd = 0x19; seg->size = sizeof(*seg); strcpy(seg->name, "__TEXT"); seg->vmsize = 0x1000;
    seg = seg + 1;
    seg->cmd = 0x19; seg->size = sizeof(*seg) + sizeof(*sect); strcpy(seg->name, "__DATA"); seg->vmaddr = 0x2000;
    seg->vmsize = 0x1000; seg->initprot = 3; seg->nsects = 1;
    sect = (void *)(seg + 1);
    memcpy(sect->name, "__la_symbol_ptr", 16); sect->addr = 0x2100; sect->size = 24; sect->first = 1;
    seg = (void *)(sect + 1);
    seg->cmd = 0x19; seg->size = sizeof(*seg); strcpy(seg->name, "__LINKEDIT"); seg->vmaddr = 0x3000;
    seg->vmsize = 0x1000; seg->fileoff = 0x1800; seg->filesize = 0x1000;
    st = (void *)(seg + 1);
    st->cmd = 2; st->size = sizeof(*st); st->symoff = 0x1800; st->nsyms = 2; st->stroff = 0x1900; st->strsize = 64;
    dy = (void *)(st + 1);
    dy->cmd = 0xb; dy->size = sizeof(*dy); dy->indirectoff = 0x1a00; dy->nindirect = 4;
    h->cmds_size = (BYTE *)(dy + 1) - (BYTE *)(h + 1);
    memcpy(b + 0x3100, "\0_dispatch_after\0_dispatch_time", 32);
    sym[0].name = 1; sym[1].name = 17;
    ((uint32_t *)(b + 0x3200))[1] = 0x80000000; ((uint32_t *)(b + 0x3200))[2] = 0; ((uint32_t *)(b + 0x3200))[3] = 1;
    *slot = (void **)(b + 0x2100) + 2;
    return b;
}

static BYTE *load(const char *path, size_t *text_end)
{
    FILE *f = fopen(path, "rb");
    BYTE *file, *b;
    long n;
    uint32_t i, pos = sizeof(struct ui_macho_header);
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    file = malloc(n);
    n = (long)fread(file, 1, n, f); fclose(f);
    b = VirtualAlloc(NULL, 0x200000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (i = 0; i < ((struct ui_macho_header *)file)->ncmds; i++)
    {
        struct ui_macho_segment *s = (void *)(file + pos);
        if (s->cmd == 0x19)
        {
            memcpy(b + s->vmaddr, file + s->fileoff, s->filesize);
            if (!strcmp(s->name, "__DATA_CONST")) *text_end = s->vmaddr + 0x100;
        }
        pos += s->size;
    }
    return b;
}

int main(int argc, char **argv)
{
    void **slot, **found;
    uint64_t size = 0;
    BYTE *b = synthetic(&slot);

    found = ui_macho_slot(b, "_dispatch_time", &size);
    CHECK(found == slot && size == 0x4000);
    CHECK(!ui_macho_slot(b, "_dispatch_tim", &size));
    *slot = b + 0x800;                          /* not looked up yet */
    CHECK(!ui_hole_patch(b + 0x2004) && *slot == b + 0x800);
    *slot = (void *)real_time;
    CHECK(ui_hole_patch(b + 0x2004) && *slot != (void *)real_time);
    CHECK(((time_fn)*slot)(7, 250000000) == 42 && seen_when == 7 && seen_delta == 15000000);
    CHECK(((time_fn)*slot)(8, 249999999) == 42 && seen_when == 8 && seen_delta == 249999999);
    CHECK(((time_fn)*slot)(9, 0x1000000000ll + 250000000) == 42 && seen_delta == 0x1000000000ll + 250000000);
    ((struct ui_macho_header *)b)->cpu = 0x0100000c;
    CHECK(!ui_macho_slot(b, "_dispatch_time", &size));
    ui_hole_try();                              /* no WineMetalGL here: nothing happens, asked again later */
    CHECK(ui_hole.state == 0 && ui_hole.tries == 1);
    if (argc > 1)
    {
        size_t table = 0;
        BYTE *r = load(argv[1], &table);
        CHECK(r && table && (found = ui_macho_slot(r, "_dispatch_time", &size)));
        if (r && found)
        {
            printf("%s: pointer at %llx of %llx\n", argv[1], (unsigned long long)((BYTE *)found - r), (unsigned long long)size);
            *found = (void *)real_time;
            CHECK(ui_hole_patch(r + table) && ((time_fn)*found)(1, 250000000) == 42 && seen_delta == 15000000);
        }
    }
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
