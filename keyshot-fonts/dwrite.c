/* dwrite.dll for KeyShot: passes everything to Wine's DirectWrite and corrects what goes wrong between Qt and Wine. It is
 * the one library of ours that only KeyShot loads, so the parts that are not about letters are here too:
 *
 *   letter spacing   below                                                                    docs/keyshot-fonts.md
 *   font name        "Selawik Light" back to "Selawik", else Qt uses Tahoma   SE_KS_FONTNAME=0 turns it off   same file
 *   window size      the Mac window and the program's window stay equal        SE_KS_WINDOW=0    docs/keyshot-window.md
 *
 * Letter spacing: Qt draws text on a Retina screen by asking DirectWrite for a small letter (9 px) and a transform that enlarges it
 * (2.5x). Wine fits the outline to the pixel grid of the small size first and enlarges it afterwards, so a stem that
 * moved by half a pixel ends up more than a pixel off: "Rend er", "Works paces". Windows fits it to the final size.
 * Here the letter is requested at a large size with a transform that shrinks it, which gives the same final size
 * without the visible shift.
 */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite_2.h>
#include <string.h>

#define LARGE_EM 512.0f

typedef HRESULT (WINAPI *create_factory_fn)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
typedef HRESULT (STDMETHODCALLTYPE *create_analysis_fn)(IDWriteFactory2 *, const DWRITE_GLYPH_RUN *,
    const DWRITE_MATRIX *, DWRITE_RENDERING_MODE, DWRITE_MEASURING_MODE, DWRITE_GRID_FIT_MODE,
    DWRITE_TEXT_ANTIALIAS_MODE, FLOAT, FLOAT, IDWriteGlyphRunAnalysis **);

static create_analysis_fn real_create_analysis;

static HRESULT STDMETHODCALLTYPE create_analysis(IDWriteFactory2 *factory, const DWRITE_GLYPH_RUN *run,
    const DWRITE_MATRIX *transform, DWRITE_RENDERING_MODE rendering_mode, DWRITE_MEASURING_MODE measuring_mode,
    DWRITE_GRID_FIT_MODE grid_fit_mode, DWRITE_TEXT_ANTIALIAS_MODE antialias_mode, FLOAT x, FLOAT y,
    IDWriteGlyphRunAnalysis **analysis)
{
    DWRITE_GLYPH_RUN large;
    DWRITE_GLYPH_OFFSET offset;
    DWRITE_MATRIX shrink;
    FLOAT advance, k;

    /* Qt asks for one letter at a time. Unscaled text and whole lines (Direct2D) go through unchanged. */
    if (!run || run->glyphCount != 1 || !transform || measuring_mode != DWRITE_MEASURING_MODE_NATURAL
            || !(run->fontEmSize > 0.0f) || run->fontEmSize >= LARGE_EM
            || (transform->m11 == 1.0f && transform->m12 == 0.0f && transform->m21 == 0.0f && transform->m22 == 1.0f))
        return real_create_analysis(factory, run, transform, rendering_mode, measuring_mode, grid_fit_mode,
            antialias_mode, x, y, analysis);

    k = LARGE_EM / run->fontEmSize;
    large = *run;
    large.fontEmSize = LARGE_EM;
    if (run->glyphAdvances) {
        advance = run->glyphAdvances[0] * k;
        large.glyphAdvances = &advance;
    }
    if (run->glyphOffsets) {
        offset.advanceOffset = run->glyphOffsets[0].advanceOffset * k;
        offset.ascenderOffset = run->glyphOffsets[0].ascenderOffset * k;
        large.glyphOffsets = &offset;
    }
    shrink = *transform;
    shrink.m11 /= k;
    shrink.m12 /= k;
    shrink.m21 /= k;
    shrink.m22 /= k;
    return real_create_analysis(factory, &large, &shrink, rendering_mode, measuring_mode, grid_fit_mode,
        antialias_mode, x * k, y * k, analysis);
}

static void hook_factory(IUnknown *unknown)
{
    IDWriteFactory2 *factory;
    create_analysis_fn *slot;
    DWORD old;

    if (FAILED(IUnknown_QueryInterface(unknown, &IID_IDWriteFactory2, (void **)&factory)))
        return;
    slot = (create_analysis_fn *)&factory->lpVtbl->IDWriteFactory2_CreateGlyphRunAnalysis;
    /* Shared and isolated factories have their own table with the same function in it. */
    if (*slot != create_analysis && (!real_create_analysis || *slot == real_create_analysis)
            && VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
        real_create_analysis = *slot;
        *slot = create_analysis;
        VirtualProtect(slot, sizeof(*slot), old, &old);
    }
    IDWriteFactory2_Release(factory);
}

/* ---- The other parts: calls of Qt to user32 that go through here first ---- */

typedef BOOL (WINAPI *spi_fn)(UINT, UINT, void *, UINT);
typedef BOOL (WINAPI *spi_dpi_fn)(UINT, UINT, void *, UINT, UINT);
typedef HWND (WINAPI *create_window_fn)(DWORD, const WCHAR *, const WCHAR *, DWORD, int, int, int, int, HWND, HMENU,
    HINSTANCE, void *);

static spi_fn real_spi;
static spi_dpi_fn real_spi_dpi;
static create_window_fn real_create_window;
static BOOL fix_font_name, fix_window;
static HANDLE size_log = INVALID_HANDLE_VALUE;

/* With a macOS language other than US English, Wine answers with the name of another weight: "Selawik Light" where the
 * registry says "Selawik". DirectWrite has no family of that name, so Qt falls back to Tahoma. Only a name that is the
 * registry's plus something is put right. */
static void restore_name(LOGFONTW *font, const WCHAR *value)
{
    BYTE data[256];
    const LOGFONTW *wanted = (const LOGFONTW *)data;
    DWORD size = sizeof(data);
    int len;

    memset(data, 0, sizeof(data));
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", value, RRF_RT_REG_BINARY, NULL, data, &size)
            || size < sizeof(LOGFONTW) || wanted->lfFaceName[LF_FACESIZE - 1])
        return;
    len = lstrlenW(wanted->lfFaceName);
    if (len && !wcsncmp(font->lfFaceName, wanted->lfFaceName, len) && font->lfFaceName[len] == ' ')
        lstrcpyW(font->lfFaceName, wanted->lfFaceName);
}

static void restore_names(UINT action, void *data)
{
    if (!data) return;
    if (action == SPI_GETNONCLIENTMETRICS) {
        NONCLIENTMETRICSW *metrics = data;
        restore_name(&metrics->lfCaptionFont, L"CaptionFont");
        restore_name(&metrics->lfSmCaptionFont, L"SmCaptionFont");
        restore_name(&metrics->lfMenuFont, L"MenuFont");
        restore_name(&metrics->lfStatusFont, L"StatusFont");
        restore_name(&metrics->lfMessageFont, L"MessageFont");
    } else if (action == SPI_GETICONTITLELOGFONT)
        restore_name(data, L"IconFont");
    else if (action == SPI_GETICONMETRICS)
        restore_name(&((ICONMETRICSW *)data)->lfFont, L"IconFont");
}

static BOOL WINAPI my_spi(UINT action, UINT param, void *data, UINT flags)
{
    BOOL ret = real_spi(action, param, data, flags);
    if (ret && fix_font_name) restore_names(action, data);
    return ret;
}

static BOOL WINAPI my_spi_dpi(UINT action, UINT param, void *data, UINT flags, UINT dpi)
{
    BOOL ret = real_spi_dpi(action, param, data, flags, dpi);
    if (ret && fix_font_name) restore_names(action, data);
    return ret;
}

/* The part of a window around its client area, in pixels. */
static SIZE frame_size(HWND hwnd)
{
    RECT window, client;
    SIZE size = {0, 0};

    if (GetWindowRect(hwnd, &window) && GetClientRect(hwnd, &client)) {
        size.cx = window.right - window.left - client.right;
        size.cy = window.bottom - window.top - client.bottom;
    }
    return size;
}

/* A Mac window is a whole number of points, so on a Retina screen its content has an even number of pixels. */
static int even_size(int size, int frame)
{
    return size > frame ? size + ((size - frame) & 1) : size;
}

/* Wine asks for the smallest size once, when a drag starts, and tells macOS. When the program raises it during the drag,
 * the Mac window still gets smaller while the program's does not, and the top of the drawing stays cut off. Here every
 * step of the drag is held to the size the program allows at that moment, but never to more than fits on the screen.
 * Wine can send WM_SIZING while the thread counts in 96-DPI units; the sizes in it are always the window's own. */
static void hold_min_size(HWND hwnd, WPARAM edge, RECT *rect)
{
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(hwnd));
    MINMAXINFO info;
    MONITORINFO monitor;
    SIZE frame = frame_size(hwnd);
    LONG width, height;

    memset(&info, 0, sizeof(info));
    info.ptMinTrackSize.x = GetSystemMetrics(SM_CXMINTRACK);
    info.ptMinTrackSize.y = GetSystemMetrics(SM_CYMINTRACK);
    info.ptMaxTrackSize.x = GetSystemMetrics(SM_CXMAXTRACK);
    info.ptMaxTrackSize.y = GetSystemMetrics(SM_CYMAXTRACK);
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0, (LPARAM)&info);
    width = even_size(info.ptMinTrackSize.x, frame.cx);
    height = even_size(info.ptMinTrackSize.y, frame.cy);
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
        width = min(width, monitor.rcWork.right - monitor.rcWork.left);
        height = min(height, monitor.rcWork.bottom - monitor.rcWork.top);
    }
    if (old) SetThreadDpiAwarenessContext(old);
    if (rect->right - rect->left < width) {
        if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) rect->left = rect->right - width;
        else rect->right = rect->left + width;
    }
    if (rect->bottom - rect->top < height) {
        if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) rect->top = rect->bottom - height;
        else rect->bottom = rect->top + height;
    }
}

/* The largest size of a window with a title bar that fits on its screen, in pixels: Wine's size of a maximized window. */
static BOOL largest_size(HWND hwnd, SIZE *size)
{
    MONITORINFO monitor;
    LONG title_bar;
    SIZE frame;
    RECT client;

    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) return FALSE;
    /* The Mac title bar is a little higher than the one Wine counts with. */
    title_bar = MulDiv(3, GetDpiForWindow(hwnd), 192);
    frame = frame_size(hwnd);
    size->cx = monitor.rcWork.right - monitor.rcWork.left + frame.cx;
    size->cy = monitor.rcWork.bottom - monitor.rcWork.top - title_bar;
    /* In macOS's full screen there is no title bar and no Dock: the contents fill the screen, with or without the strip next to
     * the camera. */
    if (GetClientRect(hwnd, &client) && MapWindowPoints(hwnd, NULL, (POINT *)&client, 2)
            && client.top <= monitor.rcWork.top + title_bar && client.bottom >= monitor.rcMonitor.bottom - title_bar)
        size->cy = client.bottom - client.top + frame.cy;
    return size->cx > 0 && size->cy > 0;
}

static BOOL has_title_bar(HWND hwnd)
{
    return (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
}

/* Writes a line to the file in SE_KS_SIZELOG; app/dock-name.c writes the sizes of the Mac windows to the same file. */
static void log_size(HWND hwnd, const char *what, int x, int y, int cx, int cy)
{
    char line[256];
    RECT window = {0, 0, 0, 0}, client = {0, 0, 0, 0};
    FILETIME time;
    ULONGLONG ms;
    DWORD written;
    int len;

    if (size_log == INVALID_HANDLE_VALUE) return;
    GetSystemTimeAsFileTime(&time);
    ms = ((((ULONGLONG)time.dwHighDateTime << 32) | time.dwLowDateTime) - 116444736000000000ULL) / 10000;
    GetWindowRect(hwnd, &window);
    GetClientRect(hwnd, &client);
    len = wsprintfA(line, "%lu.%03lu WIN %p %s %d,%d %dx%d | window %ld,%ld %ldx%ld client %ldx%ld zoomed %d\n",
        (DWORD)(ms / 1000), (DWORD)(ms % 1000), hwnd, what, x, y, cx, cy, window.left, window.top,
        window.right - window.left, window.bottom - window.top, client.right, client.bottom, IsZoomed(hwnd));
    WriteFile(size_log, line, len, &written, NULL);
}

/* Wine and macOS each keep a size for a window. When the program picks another size while Wine handles a new size from
 * macOS, Wine does not pass it on, and the two stay different: the drawing is cut off at the top or leaves an empty band
 * there. So after every change, once the window has been still for a moment, Wine is made to compare the two and to set the
 * Mac window again. It does nothing when they are equal. */
#define SYNC_TIMER 0x5e4b53
#define SYNC_DELAY 120 /* ms */

static void sync_mac_window(HWND hwnd)
{
    static HWND last;
    static DWORD last_time;
    static int repeats;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    RECT window = {0, 0, 0, 0};
    SIZE largest;
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(hwnd));

    /* Should macOS keep refusing a size, then stop after a few times instead of asking for ever. */
    if (hwnd != last || GetTickCount() - last_time > 1000) repeats = 0;
    last = hwnd;
    last_time = GetTickCount();
    if (++repeats <= 5 && IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
        log_size(hwnd, "sync", 0, 0, 0, 0);
        /* too large for the screen after all, for instance after full screen: limit_to_screen() makes it smaller */
        if (!IsZoomed(hwnd) && GetWindowRect(hwnd, &window) && largest_size(hwnd, &largest)
                && window.bottom - window.top > largest.cy)
            flags &= ~SWP_NOSIZE;
        SetWindowPos(hwnd, NULL, 0, 0, window.right - window.left, window.bottom - window.top, flags);
    }
    if (old) SetThreadDpiAwarenessContext(old);
}

/* A window that is taller than the screen can never be equal to its Mac window, which macOS keeps on the screen. */
static void limit_to_screen(HWND hwnd, LONG *width, LONG *height)
{
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(hwnd));
    SIZE largest;

    if (!IsZoomed(hwnd) && largest_size(hwnd, &largest)) {
        *width = min(*width, largest.cx);
        *height = min(*height, largest.cy);
    }
    if (old) SetThreadDpiAwarenessContext(old);
}

/* When the program asks for a size that is too large and the window already has the largest one, nothing changes, so Windows
 * sends no new size. Qt then goes on with the size it asked for, and the bottom of KeyShot's window is missing. So the window
 * is made a little lower and higher again. */
static void tell_size(HWND hwnd)
{
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(hwnd));
    const UINT flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
    RECT window;

    if (!IsZoomed(hwnd) && !IsIconic(hwnd) && GetWindowRect(hwnd, &window)) {
        SetWindowPos(hwnd, NULL, 0, 0, window.right - window.left, window.bottom - window.top - 2, flags);
        SetWindowPos(hwnd, NULL, 0, 0, window.right - window.left, window.bottom - window.top, flags);
    }
    if (old) SetThreadDpiAwarenessContext(old);
}

/* KeyShot raises its smallest height, for instance for a portrait picture, and then its window grows downwards from where it
 * is, past the bottom of the screen. Such a window is moved up, but only when its height was not chosen by hand.
 * made_taller: macOS or the program asked for less than the smallest height. */
static void keep_bottom_on_screen(HWND hwnd, BOOL sized_by_hand, BOOL made_taller)
{
    static const WCHAR height_name[] = L"SeKeyShotHeight";
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(hwnd));
    MONITORINFO monitor;
    RECT window, client;
    LONG height, before = (LONG)(LONG_PTR)GetPropW(hwnd, height_name);

    monitor.cbSize = sizeof(monitor);
    if (IsWindowVisible(hwnd) && !IsIconic(hwnd) && !IsZoomed(hwnd) && GetWindowRect(hwnd, &window)
            && GetClientRect(hwnd, &client)
            && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
        height = window.bottom - window.top;
        SetPropW(hwnd, height_name, (HANDLE)(LONG_PTR)height);
        MapWindowPoints(hwnd, NULL, (POINT *)&client, 2);
        if (!sized_by_hand && ((before && height > before) || made_taller) && client.bottom > monitor.rcWork.bottom
                && client.bottom - client.top <= monitor.rcWork.bottom - monitor.rcWork.top)
            SetWindowPos(hwnd, NULL, window.left, window.top - (client.bottom - monitor.rcWork.bottom), 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }
    if (old) SetThreadDpiAwarenessContext(old);
}

static const WCHAR old_proc_name[] = L"SeKeyShotWindowProc";

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    static BOOL dragging, sized_by_hand; /* there is one drag at a time */
    static BOOL made_taller, size_refused, telling_size;
    int asked_height;
    WNDPROC old_proc = (WNDPROC)GetPropW(hwnd, old_proc_name);
    LRESULT ret;

    if (!old_proc) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
    case WM_SIZING:
        if (lparam) {
            sized_by_hand = TRUE;
            hold_min_size(hwnd, wparam, (RECT *)lparam);
            CallWindowProcW(old_proc, hwnd, message, wparam, lparam);
            return TRUE;
        }
        break;
    case WM_GETMINMAXINFO:
        ret = CallWindowProcW(old_proc, hwnd, message, wparam, lparam);
        if (lparam && has_title_bar(hwnd)) {
            MINMAXINFO *info = (MINMAXINFO *)lparam;
            limit_to_screen(hwnd, &info->ptMinTrackSize.x, &info->ptMinTrackSize.y);
        }
        return ret;
    case WM_WINDOWPOSCHANGING:
        asked_height = lparam ? ((WINDOWPOS *)lparam)->cy : 0;
        ret = CallWindowProcW(old_proc, hwnd, message, wparam, lparam);
        if (lparam && !(((WINDOWPOS *)lparam)->flags & SWP_NOSIZE) && has_title_bar(hwnd)) {
            WINDOWPOS *pos = (WINDOWPOS *)lparam;
            LONG width = pos->cx, height = pos->cy;
            RECT now;
            if (height > asked_height) made_taller = TRUE;
            log_size(hwnd, "asked", pos->x, pos->y, pos->cx, pos->cy);
            limit_to_screen(hwnd, &width, &height);
            if (telling_size) height = asked_height; /* also below its smallest height */
            else if ((width != pos->cx || height != pos->cy) && GetWindowRect(hwnd, &now)
                    && now.right - now.left == width && now.bottom - now.top == height) {
                size_refused = TRUE;
                SetTimer(hwnd, SYNC_TIMER, SYNC_DELAY, NULL);
            }
            pos->cx = width;
            pos->cy = height;
        }
        return ret;
    case WM_WINDOWPOSCHANGED:
        ret = CallWindowProcW(old_proc, hwnd, message, wparam, lparam);
        if (lparam && (((WINDOWPOS *)lparam)->flags & (SWP_NOSIZE | SWP_NOMOVE)) != (SWP_NOSIZE | SWP_NOMOVE)
                && IsWindow(hwnd) && has_title_bar(hwnd)) {
            const WINDOWPOS *pos = (const WINDOWPOS *)lparam;
            log_size(hwnd, "changed", pos->x, pos->y, pos->cx, pos->cy);
            SetTimer(hwnd, SYNC_TIMER, SYNC_DELAY, NULL);
        }
        return ret;
    case WM_TIMER:
        if (wparam != SYNC_TIMER) break;
        if (dragging) return 0; /* until it ends; a new period of the timer follows */
        KillTimer(hwnd, SYNC_TIMER);
        if (size_refused) {
            size_refused = FALSE;
            telling_size = TRUE;
            tell_size(hwnd);
            telling_size = FALSE;
        }
        sync_mac_window(hwnd);
        keep_bottom_on_screen(hwnd, sized_by_hand, made_taller);
        sized_by_hand = made_taller = FALSE;
        return 0;
    case WM_ENTERSIZEMOVE:
        dragging = TRUE;
        break;
    case WM_EXITSIZEMOVE:
        dragging = FALSE;
        SetTimer(hwnd, SYNC_TIMER, SYNC_DELAY, NULL);
        break;
    case WM_DISPLAYCHANGE:
        if (has_title_bar(hwnd)) SetTimer(hwnd, SYNC_TIMER, SYNC_DELAY, NULL);
        break;
    case WM_NCDESTROY:
        RemovePropW(hwnd, old_proc_name);
        RemovePropW(hwnd, L"SeKeyShotHeight");
        if ((WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == window_proc)
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)old_proc);
        break;
    }
    return CallWindowProcW(old_proc, hwnd, message, wparam, lparam);
}

static HWND WINAPI my_create_window(DWORD ex_style, const WCHAR *class_name, const WCHAR *title, DWORD style, int x, int y,
    int width, int height, HWND parent, HMENU menu, HINSTANCE instance, void *param)
{
    HWND hwnd = real_create_window(ex_style, class_name, title, style, x, y, width, height, parent, menu, instance, param);
    WNDPROC old_proc;

    if (hwnd && parent != HWND_MESSAGE && !(style & WS_CHILD) && fix_window
            && (old_proc = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC)) && SetPropW(hwnd, old_proc_name, (HANDLE)old_proc))
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)window_proc);
    return hwnd;
}

/* Sends the calls of one library to user32 through the functions above. */
static void redirect_calls(const WCHAR *module_name)
{
    const struct { const char *name; void *replacement, **original; } calls[] = {
        { "SystemParametersInfoW",      my_spi,           (void **)&real_spi },
        { "SystemParametersInfoForDpi", my_spi_dpi,       (void **)&real_spi_dpi },
        { "CreateWindowExW",            my_create_window, (void **)&real_create_window },
    };
    BYTE *base = (BYTE *)GetModuleHandleW(module_name);
    const IMAGE_DATA_DIRECTORY *dir;
    const IMAGE_IMPORT_DESCRIPTOR *import;
    const IMAGE_THUNK_DATA *name;
    IMAGE_THUNK_DATA *slot;
    DWORD old;
    size_t i;

    if (!base) return;
    dir = &((IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew))->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress) return;
    for (import = (void *)(base + dir->VirtualAddress); import->Name; import++) {
        if (lstrcmpiA((char *)base + import->Name, "user32.dll") || !import->OriginalFirstThunk) continue;
        name = (void *)(base + import->OriginalFirstThunk);
        slot = (void *)(base + import->FirstThunk);
        for (; name->u1.AddressOfData; name++, slot++) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            for (i = 0; i < ARRAYSIZE(calls); i++) {
                if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(base + name->u1.AddressOfData))->Name, calls[i].name)) continue;
                if (*calls[i].original && (void *)slot->u1.Function == *calls[i].original
                        && VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
                    slot->u1.Function = (ULONG_PTR)calls[i].replacement;
                    VirtualProtect(slot, sizeof(*slot), old, &old);
                }
            }
        }
    }
}

static void redirect_qt(void)
{
    redirect_calls(L"Qt6Gui.dll");
    redirect_calls(L"Qt6Widgets.dll");
    redirect_calls(L"qwindows.dll");
}

/* Qt loads qwindows.dll, which makes the windows, after this library. */
static void CALLBACK library_loaded(ULONG reason, const void *data, void *context)
{
    (void)data; (void)context;
    if (reason == 1 /* loaded */) redirect_qt();
}

static BOOL enabled(const char *name)
{
    char value[8];
    return GetEnvironmentVariableA(name, value, sizeof(value)) != 1 || value[0] != '0';
}

static void open_size_log(void)
{
    WCHAR path[MAX_PATH] = L"\\\\?\\unix";
    const int prefix = lstrlenW(path);

    if (GetEnvironmentVariableW(L"SE_KS_SIZELOG", path + prefix, MAX_PATH - prefix) - 1 < (DWORD)(MAX_PATH - prefix - 1)
            && path[prefix] == '/')
        size_log = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    typedef LONG (NTAPI *register_fn)(ULONG, void (CALLBACK *)(ULONG, const void *, void *), void *, void **);
    static void *cookie;
    register_fn notify;
    HMODULE user32;

    (void)instance; (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    fix_font_name = enabled("SE_KS_FONTNAME");
    fix_window = enabled("SE_KS_WINDOW");
    open_size_log();
    if (!(fix_font_name || fix_window) || !(user32 = GetModuleHandleW(L"user32.dll"))) return TRUE;
    real_spi = (spi_fn)(void *)GetProcAddress(user32, "SystemParametersInfoW");
    real_spi_dpi = (spi_dpi_fn)(void *)GetProcAddress(user32, "SystemParametersInfoForDpi");
    real_create_window = (create_window_fn)(void *)GetProcAddress(user32, "CreateWindowExW");
    if ((notify = (register_fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification")))
        notify(0, library_loaded, NULL, &cookie);
    return TRUE;
}

__declspec(dllexport) HRESULT WINAPI DWriteCreateFactory(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown **factory)
{
    static SRWLOCK lock = SRWLOCK_INIT;
    static create_factory_fn real_create_factory;
    WCHAR path[MAX_PATH + 16];
    HMODULE module;
    HRESULT hr;
    UINT len;

    redirect_qt(); /* in case Windows' notice of loaded libraries did not reach us */
    AcquireSRWLockExclusive(&lock);
    if (!real_create_factory) {
        len = GetSystemDirectoryW(path, MAX_PATH);
        lstrcpyW(path + len, L"\\dwrite.dll");
        if ((module = LoadLibraryW(path)))
            real_create_factory = (create_factory_fn)(void *)GetProcAddress(module, "DWriteCreateFactory");
    }
    if (!real_create_factory || real_create_factory == DWriteCreateFactory) {
        real_create_factory = NULL;
        ReleaseSRWLockExclusive(&lock);
        return E_FAIL;
    }
    hr = real_create_factory(type, iid, factory);
    if (SUCCEEDED(hr))
        hook_factory(*factory);
    ReleaseSRWLockExclusive(&lock);
    return hr;
}
