/* UI speed: work that costs next to nothing on Windows but a round trip to wineserver (another process) in Wine.
 * See docs/ui-speed.md for the measurements. Included by memdc_gl.c and by tests/ui_speed_test.c.
 *
 *   ui_reg_*   MEMDC_GL_REG_CACHE   registry snapshots for jengine.dll's preference reader
 *   ui_ole_*   MEMDC_GL_OLEMENU     the message hooks of ole32's OleSetMenuDescriptor, without real Windows hooks
 */
#ifndef UI_SPEED_H
#define UI_SPEED_H

#include <windows.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Redirects mod's import dll!fn to repl. Returns the previous target, or NULL if mod does not import it. */
static void *ui_patch_import(HMODULE mod, const char *dll, const char *fn, void *repl)
{
    BYTE *b = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;

    if (!mod || ((IMAGE_DOS_HEADER *)b)->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return NULL;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd->VirtualAddress); imp->Name; imp++)
    {
        IMAGE_THUNK_DATA *name, *iat;
        if (_stricmp((char *)(b + imp->Name), dll)) continue;
        name = (IMAGE_THUNK_DATA *)(b + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        iat = (IMAGE_THUNK_DATA *)(b + imp->FirstThunk);
        for (; name->u1.AddressOfData; name++, iat++)
        {
            void *old = (void *)(ULONG_PTR)iat->u1.Function;
            DWORD prot;
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name, fn)) continue;
            if (old == repl || !VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &prot)) return NULL;
            iat->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&iat->u1.Function, sizeof(void *), prot, &prot);
            return old;
        }
    }
    return NULL;
}

/* ---- Registry snapshots ------------------------------------------------------------------------------------------
 *
 * jengine.dll looks a preference up in memory first. If it was never stored (CommandBarMinimized, most Pathfinder*
 * ones), it re-reads the whole registry key of that preference set, and does so again on every lookup: its mouse hook
 * asks for CommandBarMinimized on every single mouse message. Each value read is one or two wineserver round trips.
 *
 * A key that is opened read-only again and again is therefore read once and then answered from memory. The key handle
 * stays open and real, so a function that is not redirected here still works on it. RegNotifyChangeKeyValue drops the
 * snapshot as soon as anybody (this process or another one) changes the key. */
#define UI_REG_KEYS   64
#define UI_REG_VALUES 1024
#define UI_REG_BYTES  (512 * 1024)
#define UI_REG_TTL_MS 5000   /* safety net for changes that Wine does not report, e.g. deleting the key itself */

struct ui_reg_value { WCHAR *name; DWORD name_len, type, size; BYTE *data; };
struct ui_reg_sub { WCHAR *name; DWORD name_len; WCHAR *cls; DWORD cls_len; FILETIME ft; };
struct ui_reg_key
{
    HKEY h, root;
    WCHAR *path;
    LONG refs;
    BOOL dead;              /* changed: the handle is still in use, answers come from the registry again */
    HANDLE ev;
    ULONGLONG born, checked;
    DWORD n_sub, max_sub, max_cls, n_val, max_name, max_data, sd_len;
    DWORD last;             /* value that was enumerated last */
    FILETIME ft;
    struct ui_reg_value *val;
    struct ui_reg_sub *sub;
};

static struct
{
    BOOL on;
    CRITICAL_SECTION cs;
    struct ui_reg_key *key[UI_REG_KEYS];
    struct { DWORD hash, count; ULONGLONG first; } seen[256];
    LSTATUS (WINAPI *open)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
    LSTATUS (WINAPI *info)(HKEY, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, LPDWORD, PFILETIME);
    LSTATUS (WINAPI *enum_key)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPWSTR, LPDWORD, PFILETIME);
    LSTATUS (WINAPI *enum_value)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
    LSTATUS (WINAPI *query)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
    LSTATUS (WINAPI *close)(HKEY);
    LSTATUS (WINAPI *set_value)(HKEY, LPCWSTR, DWORD, DWORD, const BYTE *, DWORD);
    LSTATUS (WINAPI *del_value)(HKEY, LPCWSTR);
    LSTATUS (WINAPI *del_key)(HKEY, LPCWSTR);
    LSTATUS (WINAPI *restore)(HKEY, LPCWSTR, DWORD);
    LSTATUS (WINAPI *notify)(HKEY, BOOL, DWORD, HANDLE, BOOL);
    volatile LONG opens, hits, builds;
} ui_reg;

static void ui_reg_free(struct ui_reg_key *k)
{
    DWORD i;
    if (!k) return;
    if (k->h) ui_reg.close(k->h);
    if (k->ev) CloseHandle(k->ev);
    for (i = 0; k->val && i < k->n_val; i++) { free(k->val[i].name); free(k->val[i].data); }
    for (i = 0; k->sub && i < k->n_sub; i++) { free(k->sub[i].name); free(k->sub[i].cls); }
    free(k->val);
    free(k->sub);
    free(k->path);
    free(k);
}

/* Reads everything there is to know about k->h. FALSE if it changed meanwhile, is too big or cannot be read. */
static BOOL ui_reg_read(struct ui_reg_key *k)
{
    DWORD i, len, clen, size, total = 0, n_val, n_sub;
    WCHAR *name = NULL, *cls = NULL;
    BOOL ok = FALSE;

    if (ui_reg.info(k->h, NULL, NULL, NULL, &n_sub, &k->max_sub, &k->max_cls, &n_val, &k->max_name, &k->max_data,
                    &k->sd_len, &k->ft)) return FALSE;
    if (n_val > UI_REG_VALUES || n_sub > UI_REG_VALUES || k->max_data > UI_REG_BYTES) return FALSE;
    k->val = calloc(n_val + 1, sizeof(*k->val));
    k->sub = calloc(n_sub + 1, sizeof(*k->sub));
    name = malloc((max(k->max_name, k->max_sub) + 1) * sizeof(WCHAR));
    cls = malloc((k->max_cls + 1) * sizeof(WCHAR));
    if (!k->val || !k->sub || !name || !cls) goto done;
    k->n_val = n_val;
    k->n_sub = n_sub;
    for (i = 0; i < n_val; i++)
    {
        struct ui_reg_value *v = &k->val[i];
        /* room for the terminator that RegQueryValueExW adds to an unterminated string */
        if (!(v->data = calloc(1, (size_t)k->max_data + 2 * sizeof(WCHAR)))) goto done;
        len = k->max_name + 1;
        size = k->max_data;
        if (ui_reg.enum_value(k->h, i, name, &len, NULL, &v->type, v->data, &size)) goto done;
        if (!(v->name = malloc((len + 1) * sizeof(WCHAR)))) goto done;
        memcpy(v->name, name, len * sizeof(WCHAR));
        v->name[len] = 0;
        v->name_len = len;
        v->size = size;
        if ((total += size) > UI_REG_BYTES) goto done;
    }
    for (i = 0; i < n_sub; i++)
    {
        struct ui_reg_sub *s = &k->sub[i];
        len = k->max_sub + 1;
        clen = k->max_cls + 1;
        if (ui_reg.enum_key(k->h, i, name, &len, NULL, cls, &clen, &s->ft)) goto done;
        if (!(s->name = malloc((len + 1) * sizeof(WCHAR))) || !(s->cls = malloc((clen + 1) * sizeof(WCHAR)))) goto done;
        memcpy(s->name, name, len * sizeof(WCHAR));
        memcpy(s->cls, cls, clen * sizeof(WCHAR));
        s->name[len] = s->cls[clen] = 0;
        s->name_len = len;
        s->cls_len = clen;
    }
    ok = WaitForSingleObject(k->ev, 0) == WAIT_TIMEOUT;
done:
    free(name);
    free(cls);
    return ok;
}

/* Takes slot i out of use; the key itself goes away with its last user. Called with the lock held. */
static void ui_reg_drop(int i)
{
    struct ui_reg_key *k = ui_reg.key[i];
    if (!k) return;
    k->dead = TRUE;
    if (k->refs > 0) return;
    ui_reg.key[i] = NULL;
    ui_reg_free(k);
}

static BOOL ui_reg_fresh(struct ui_reg_key *k)
{
    k->checked = GetTickCount64();
    return k->checked - k->born < UI_REG_TTL_MS && WaitForSingleObject(k->ev, 0) == WAIT_TIMEOUT;
}

/* The snapshot behind an open handle, or NULL if the registry has to answer. Called with the lock held. */
static struct ui_reg_key *ui_reg_find(HKEY h)
{
    int i;
    if (!h) return NULL;
    for (i = 0; i < UI_REG_KEYS; i++)
    {
        struct ui_reg_key *k = ui_reg.key[i];
        if (!k || k->h != h) continue;
        if (k->dead || k->refs <= 0) return NULL;
        /* ui_reg_open has just looked; whoever keeps the key open longer sees a change within a clock tick */
        if (GetTickCount64() != k->checked && !ui_reg_fresh(k)) { ui_reg_drop(i); return NULL; }
        return k;
    }
    return NULL;
}

/* TRUE for a key that was opened three times within ten seconds. Called with the lock held. */
static BOOL ui_reg_hot(HKEY root, const WCHAR *path)
{
    DWORD h = 2166136261u ^ (DWORD)(ULONG_PTR)root;
    ULONGLONG now = GetTickCount64();
    int i;
    for (; *path; path++) h = (h ^ towlower(*path)) * 16777619u;
    i = (h ^ (h >> 16)) & 255;
    if (ui_reg.seen[i].hash != h || now - ui_reg.seen[i].first > 10000)
    {
        ui_reg.seen[i].hash = h;
        ui_reg.seen[i].first = now;
        ui_reg.seen[i].count = 0;
    }
    return ++ui_reg.seen[i].count >= 3;
}

static LSTATUS WINAPI ui_RegOpenKeyExW(HKEY root, LPCWSTR path, DWORD opt, REGSAM sam, PHKEY out)
{
    struct ui_reg_key *k;
    LSTATUS ret;
    int i, slot = -1;

    InterlockedIncrement(&ui_reg.opens);
    if (!path || !*path || opt || sam != KEY_READ || !out || (root != HKEY_CURRENT_USER && root != HKEY_LOCAL_MACHINE))
        return ui_reg.open(root, path, opt, sam, out);

    EnterCriticalSection(&ui_reg.cs);
    for (i = 0; i < UI_REG_KEYS; i++)
    {
        k = ui_reg.key[i];
        if (!k || k->dead || k->root != root || _wcsicmp(k->path, path)) continue;
        if (!ui_reg_fresh(k)) { ui_reg_drop(i); break; }
        k->refs++;
        *out = k->h;
        LeaveCriticalSection(&ui_reg.cs);
        InterlockedIncrement(&ui_reg.hits);
        return ERROR_SUCCESS;
    }
    ret = ui_reg.open(root, path, opt, sam, out);
    if (ret || !ui_reg_hot(root, path)) goto done;

    for (i = 0; i < UI_REG_KEYS; i++)
    {
        k = ui_reg.key[i];
        if (!k) { slot = i; break; }
        if (k->refs <= 0 && (slot < 0 || k->checked < ui_reg.key[slot]->checked)) slot = i;
    }
    if (slot < 0) goto done;
    if (!(k = calloc(1, sizeof(*k)))) goto done;
    k->path = _wcsdup(path);
    k->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    k->root = root;
    k->h = *out;
    if (k->path && k->ev &&
        !ui_reg.notify(k->h, FALSE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, k->ev, TRUE) && ui_reg_read(k))
    {
        k->refs = 1;
        k->born = k->checked = GetTickCount64();
        ui_reg_drop(slot);
        ui_reg.key[slot] = k;
        InterlockedIncrement(&ui_reg.builds);
    }
    else
    {
        k->h = NULL;   /* belongs to the caller */
        ui_reg_free(k);
    }
done:
    LeaveCriticalSection(&ui_reg.cs);
    return ret;
}

static LSTATUS WINAPI ui_RegCloseKey(HKEY h)
{
    int i;
    EnterCriticalSection(&ui_reg.cs);
    for (i = 0; h && i < UI_REG_KEYS; i++)
    {
        struct ui_reg_key *k = ui_reg.key[i];
        if (!k || k->h != h || k->refs <= 0) continue;
        if (!--k->refs && k->dead) ui_reg_drop(i);
        LeaveCriticalSection(&ui_reg.cs);
        return ERROR_SUCCESS;
    }
    LeaveCriticalSection(&ui_reg.cs);
    return ui_reg.close(h);
}

static LSTATUS WINAPI ui_RegQueryInfoKeyW(HKEY h, LPWSTR cls, LPDWORD cls_len, LPDWORD res, LPDWORD n_sub, LPDWORD max_sub,
                                          LPDWORD max_cls, LPDWORD n_val, LPDWORD max_name, LPDWORD max_data,
                                          LPDWORD sd_len, PFILETIME ft)
{
    struct ui_reg_key *k;
    EnterCriticalSection(&ui_reg.cs);
    if (!cls && !cls_len && !res && (k = ui_reg_find(h)))
    {
        if (n_sub) *n_sub = k->n_sub;
        if (max_sub) *max_sub = k->max_sub;
        if (max_cls) *max_cls = k->max_cls;
        if (n_val) *n_val = k->n_val;
        if (max_name) *max_name = k->max_name;
        if (max_data) *max_data = k->max_data;
        if (sd_len) *sd_len = k->sd_len;
        if (ft) *ft = k->ft;
        LeaveCriticalSection(&ui_reg.cs);
        return ERROR_SUCCESS;
    }
    LeaveCriticalSection(&ui_reg.cs);
    return ui_reg.info(h, cls, cls_len, res, n_sub, max_sub, max_cls, n_val, max_name, max_data, sd_len, ft);
}

static LSTATUS WINAPI ui_RegEnumKeyExW(HKEY h, DWORD idx, LPWSTR name, LPDWORD len, LPDWORD res, LPWSTR cls,
                                       LPDWORD cls_len, PFILETIME ft)
{
    struct ui_reg_key *k;
    EnterCriticalSection(&ui_reg.cs);
    if (name && len && !res && (k = ui_reg_find(h)))
    {
        if (idx >= k->n_sub) { LeaveCriticalSection(&ui_reg.cs); return ERROR_NO_MORE_ITEMS; }
        if (*len > k->sub[idx].name_len && (!cls || (cls_len && *cls_len > k->sub[idx].cls_len)))
        {
            const struct ui_reg_sub *s = &k->sub[idx];
            memcpy(name, s->name, (s->name_len + 1) * sizeof(WCHAR));
            *len = s->name_len;
            if (cls) memcpy(cls, s->cls, (s->cls_len + 1) * sizeof(WCHAR));
            if (cls_len) *cls_len = s->cls_len;
            if (ft) *ft = s->ft;
            LeaveCriticalSection(&ui_reg.cs);
            return ERROR_SUCCESS;
        }
    }
    LeaveCriticalSection(&ui_reg.cs);
    return ui_reg.enum_key(h, idx, name, len, res, cls, cls_len, ft);
}

/* A string without its terminating zero: Windows adds one if there is room in the caller's buffer. Leave that to it. */
static BOOL ui_reg_unterminated(const struct ui_reg_value *v)
{
    if (v->type != REG_SZ && v->type != REG_EXPAND_SZ && v->type != REG_MULTI_SZ) return FALSE;
    return v->size < sizeof(WCHAR) || (v->size & 1) || ((const WCHAR *)v->data)[v->size / sizeof(WCHAR) - 1];
}

static LSTATUS WINAPI ui_RegEnumValueW(HKEY h, DWORD idx, LPWSTR name, LPDWORD len, LPDWORD res, LPDWORD type,
                                       LPBYTE data, LPDWORD size)
{
    struct ui_reg_key *k;
    EnterCriticalSection(&ui_reg.cs);
    if (name && len && !res && (!data || size) && (k = ui_reg_find(h)))
    {
        if (idx >= k->n_val) { LeaveCriticalSection(&ui_reg.cs); return ERROR_NO_MORE_ITEMS; }
        if (*len > k->val[idx].name_len && (!data || (*size >= k->val[idx].size && !ui_reg_unterminated(&k->val[idx]))))
        {
            const struct ui_reg_value *v = &k->val[idx];
            memcpy(name, v->name, (v->name_len + 1) * sizeof(WCHAR));
            *len = v->name_len;
            if (type) *type = v->type;
            if (data) memcpy(data, v->data, v->size);
            if (size) *size = v->size;
            k->last = idx;
            LeaveCriticalSection(&ui_reg.cs);
            return ERROR_SUCCESS;
        }
    }
    LeaveCriticalSection(&ui_reg.cs);
    return ui_reg.enum_value(h, idx, name, len, res, type, data, size);
}

static LSTATUS WINAPI ui_RegQueryValueExW(HKEY h, LPCWSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size)
{
    struct ui_reg_key *k;
    EnterCriticalSection(&ui_reg.cs);
    if (!res && (!data || size) && (k = ui_reg_find(h)))
    {
        const WCHAR *want = name ? name : L"";
        DWORD i = k->last;
        /* usually the value whose name was just enumerated */
        if (i >= k->n_val || _wcsicmp(k->val[i].name, want))
            for (i = 0; i < k->n_val && _wcsicmp(k->val[i].name, want); i++) ;
        if (i < k->n_val && !ui_reg_unterminated(&k->val[i]) && (!data || *size >= k->val[i].size))
        {
            const struct ui_reg_value *v = &k->val[i];
            if (type) *type = v->type;
            if (data) memcpy(data, v->data, v->size);
            if (size) *size = v->size;
            LeaveCriticalSection(&ui_reg.cs);
            return ERROR_SUCCESS;
        }
    }
    /* also a value that is not there: rare, and the registry knows best which error to return */
    LeaveCriticalSection(&ui_reg.cs);
    return ui_reg.query(h, name, res, type, data, size);
}

/* jengine's own changes: drop every snapshot right away instead of waiting for the next look at the event. */
static void ui_reg_drop_all(void)
{
    int i;
    EnterCriticalSection(&ui_reg.cs);
    for (i = 0; i < UI_REG_KEYS; i++) ui_reg_drop(i);
    LeaveCriticalSection(&ui_reg.cs);
}

static LSTATUS WINAPI ui_RegSetValueExW(HKEY h, LPCWSTR name, DWORD res, DWORD type, const BYTE *data, DWORD size)
{
    LSTATUS ret = ui_reg.set_value(h, name, res, type, data, size);
    ui_reg_drop_all();
    return ret;
}

static LSTATUS WINAPI ui_RegDeleteValueW(HKEY h, LPCWSTR name)
{
    LSTATUS ret = ui_reg.del_value(h, name);
    ui_reg_drop_all();
    return ret;
}

static LSTATUS WINAPI ui_RegDeleteKeyW(HKEY h, LPCWSTR name)
{
    LSTATUS ret = ui_reg.del_key(h, name);
    ui_reg_drop_all();
    return ret;
}

static LSTATUS WINAPI ui_RegRestoreKeyW(HKEY h, LPCWSTR file, DWORD flags)
{
    LSTATUS ret;
    ui_reg_drop_all();   /* a key cannot be replaced while it is open */
    ret = ui_reg.restore(h, file, flags);
    ui_reg_drop_all();
    return ret;
}

/* Redirects mod's registry imports. All of the reading functions or none: they share the handles. */
static BOOL ui_reg_patch(HMODULE mod)
{
    static const char dll[] = "advapi32.dll";
    HMODULE adv = GetModuleHandleW(L"advapi32.dll");
    static const struct { const char *name; void *repl; size_t orig; } fn[] =
    {
        { "RegCloseKey",      (void *)ui_RegCloseKey,      offsetof(__typeof__(ui_reg), close) },
        { "RegOpenKeyExW",    (void *)ui_RegOpenKeyExW,    offsetof(__typeof__(ui_reg), open) },
        { "RegQueryInfoKeyW", (void *)ui_RegQueryInfoKeyW, offsetof(__typeof__(ui_reg), info) },
        { "RegEnumKeyExW",    (void *)ui_RegEnumKeyExW,    offsetof(__typeof__(ui_reg), enum_key) },
        { "RegEnumValueW",    (void *)ui_RegEnumValueW,    offsetof(__typeof__(ui_reg), enum_value) },
        { "RegQueryValueExW", (void *)ui_RegQueryValueExW, offsetof(__typeof__(ui_reg), query) },
        { "RegSetValueExW",   (void *)ui_RegSetValueExW,   offsetof(__typeof__(ui_reg), set_value) },
        { "RegDeleteValueW",  (void *)ui_RegDeleteValueW,  offsetof(__typeof__(ui_reg), del_value) },
        { "RegDeleteKeyW",    (void *)ui_RegDeleteKeyW,    offsetof(__typeof__(ui_reg), del_key) },
        { "RegRestoreKeyW",   (void *)ui_RegRestoreKeyW,   offsetof(__typeof__(ui_reg), restore) },
    };
    size_t i;

    if (ui_reg.on || !mod || !adv) return ui_reg.on;
    if (!(ui_reg.notify = (void *)GetProcAddress(adv, "RegNotifyChangeKeyValue"))) return FALSE;
    for (i = 0; i < ARRAYSIZE(fn); i++)
        if (!(*(void **)((BYTE *)&ui_reg + fn[i].orig) = (void *)GetProcAddress(adv, fn[i].name))) return FALSE;
    InitializeCriticalSection(&ui_reg.cs);
    ui_reg.on = TRUE;
    /* closing first: no other thread may get a shared handle before RegCloseKey knows about them */
    for (i = 0; i < ARRAYSIZE(fn); i++) ui_patch_import(mod, dll, fn[i].name, fn[i].repl);
    return TRUE;
}

/* ---- OLE menu hooks ----------------------------------------------------------------------------------------------
 *
 * A sketch is an in-place active OLE object. For as long as it is open, ole32's OleSetMenuDescriptor keeps two message
 * hooks on the UI thread, which pass menu messages of the frame window on to the object. With a WH_CALLWNDPROC hook in
 * place Wine can no longer call a window procedure directly: every SendMessage takes four wineserver round trips (find
 * the hook, look for a property on the window, ask for the next hook, finish), about 300 times as long.
 *
 * ole32 only cares about four sent messages and one posted one, all of them for the frame window. So give it hook
 * handles that are not real, watch the frame window here and call the two hook procedures for just those messages. */
#define UI_OLE_GETMSG  ((HHOOK)(ULONG_PTR)0x5e01e001)
#define UI_OLE_CALLWND ((HHOOK)(ULONG_PTR)0x5e01e002)

static struct
{
    HHOOK (WINAPI *set)(int, HOOKPROC, HINSTANCE, DWORD);
    BOOL (WINAPI *unhook)(HHOOK);
    LRESULT (WINAPI *next)(HHOOK, int, WPARAM, LPARAM);
    BOOL on;                        /* ole32 is patched */
    HWND wanted;                    /* frame window of the OleSetMenuDescriptor call in progress */
    DWORD tid;                      /* thread that has the hooks, or is asking for them */
    HOOKPROC getmsg, callwnd;       /* the hook procedures while the hooks are "installed" */
    HWND frame;
    struct { HWND hwnd; WNDPROC prev; } sub[8];   /* frame windows watched so far */
    volatile LONG installs;
} ui_ole;

static LRESULT CALLBACK ui_ole_frame_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC prev = NULL;
    int i;

    for (i = 0; i < (int)ARRAYSIZE(ui_ole.sub); i++)
        if (ui_ole.sub[i].hwnd == hwnd) { prev = ui_ole.sub[i].prev; break; }
    if (!prev) return DefWindowProcW(hwnd, msg, wp, lp);
    if (ui_ole.callwnd && hwnd == ui_ole.frame &&
        (msg == WM_INITMENU || msg == WM_INITMENUPOPUP || msg == WM_MENUSELECT || msg == WM_DRAWITEM))
    {
        CWPSTRUCT cwp = { lp, wp, msg, hwnd };
        ui_ole.callwnd(HC_ACTION, 0, (LPARAM)&cwp);
    }
    if (msg == WM_NCDESTROY)
    {
        ui_ole.sub[i].hwnd = NULL;
        if ((WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == ui_ole_frame_proc)
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)prev);
    }
    return CallWindowProcW(prev, hwnd, msg, wp, lp);
}

/* Puts ui_ole_frame_proc in front of the frame window's procedure. It stays there until the window is destroyed. */
static BOOL ui_ole_watch(HWND frame)
{
    int i, slot = -1;
    WNDPROC prev;

    for (i = 0; i < (int)ARRAYSIZE(ui_ole.sub); i++)
    {
        if (ui_ole.sub[i].hwnd == frame) return TRUE;
        if (slot < 0 && !ui_ole.sub[i].hwnd) slot = i;
    }
    if (slot < 0 || !IsWindowUnicode(frame)) return FALSE;
    if (!(prev = (WNDPROC)GetWindowLongPtrW(frame, GWLP_WNDPROC))) return FALSE;
    ui_ole.sub[slot].prev = prev;
    ui_ole.sub[slot].hwnd = frame;
    if (SetWindowLongPtrW(frame, GWLP_WNDPROC, (LONG_PTR)ui_ole_frame_proc)) return TRUE;
    ui_ole.sub[slot].hwnd = NULL;
    return FALSE;
}

static HHOOK WINAPI ui_ole_SetWindowsHookExW(int id, HOOKPROC proc, HINSTANCE inst, DWORD tid)
{
    if (ui_ole.wanted && tid == ui_ole.tid && tid == GetCurrentThreadId())
    {
        if (id == WH_GETMESSAGE) { ui_ole.getmsg = proc; return UI_OLE_GETMSG; }
        if (id == WH_CALLWNDPROC)
        {
            ui_ole.frame = ui_ole.wanted;
            ui_ole.callwnd = proc;
            InterlockedIncrement(&ui_ole.installs);
            return UI_OLE_CALLWND;
        }
    }
    return ui_ole.set(id, proc, inst, tid);
}

static BOOL WINAPI ui_ole_UnhookWindowsHookEx(HHOOK hook)
{
    if (hook == UI_OLE_GETMSG) { ui_ole.getmsg = NULL; return TRUE; }
    if (hook == UI_OLE_CALLWND) { ui_ole.callwnd = NULL; ui_ole.frame = NULL; return TRUE; }
    return ui_ole.unhook(hook);
}

static LRESULT WINAPI ui_ole_CallNextHookEx(HHOOK hook, int code, WPARAM wp, LPARAM lp)
{
    if (hook == UI_OLE_GETMSG || hook == UI_OLE_CALLWND) return 0;   /* real hooks are called by Wine, not from here */
    return ui_ole.next(hook, code, wp, lp);
}

/* Around a call of OleSetMenuDescriptor(menu != NULL). Without a successful ui_ole_begin ole32 gets real hooks. */
static void ui_ole_begin(HWND frame)
{
    HMODULE ole = ui_ole.on ? NULL : GetModuleHandleW(L"ole32.dll");
    if (ole)
    {
        HMODULE usr = GetModuleHandleW(L"user32.dll");
        ui_ole.set = (void *)GetProcAddress(usr, "SetWindowsHookExW");
        ui_ole.unhook = (void *)GetProcAddress(usr, "UnhookWindowsHookEx");
        ui_ole.next = (void *)GetProcAddress(usr, "CallNextHookEx");
        /* SetWindowsHookExW last: without the other two nobody may see one of our handles */
        if (ui_ole.set && ui_ole.unhook && ui_ole.next &&
            ui_patch_import(ole, "user32.dll", "UnhookWindowsHookEx", (void *)ui_ole_UnhookWindowsHookEx) &&
            ui_patch_import(ole, "user32.dll", "CallNextHookEx", (void *)ui_ole_CallNextHookEx) &&
            ui_patch_import(ole, "user32.dll", "SetWindowsHookExW", (void *)ui_ole_SetWindowsHookExW))
            ui_ole.on = TRUE;
    }
    if (!ui_ole.on || ui_ole.callwnd || ui_ole.getmsg) return;   /* one thread at a time; others get real hooks */
    if (GetWindowThreadProcessId(frame, NULL) != GetCurrentThreadId() || !ui_ole_watch(frame)) return;
    ui_ole.tid = GetCurrentThreadId();
    ui_ole.wanted = frame;
}

static void ui_ole_end(void)
{
    if (ui_ole.tid == GetCurrentThreadId()) ui_ole.wanted = NULL;
}

/* The WH_GETMESSAGE half: a menu command for the frame may belong to the active object. Returns the message to
 * dispatch, either msg itself or the changed copy in *copy. */
static const MSG *ui_ole_dispatch(const MSG *msg, MSG *copy)
{
    if (!ui_ole.getmsg || !msg || msg->message != WM_COMMAND || msg->hwnd != ui_ole.frame || HIWORD(msg->wParam) ||
        ui_ole.tid != GetCurrentThreadId())
        return msg;
    *copy = *msg;
    ui_ole.getmsg(HC_ACTION, PM_REMOVE, (LPARAM)copy);
    return copy;
}

#endif
