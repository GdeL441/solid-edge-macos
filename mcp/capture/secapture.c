/* Window capture and input inside Edge.exe (under Wine, window surfaces are per-process).
 *
 * Loaded via secapture-inject.exe (CreateRemoteThread + LoadLibraryW). In other processes it does nothing.
 * Background thread polls C:\secapture\request-v<PROTOCOL> (UTF-8, one entry per line) every 100 ms:
 *   image  <bitblt|print>    <target.bmp>
 *   input  <sendinput|post>  <result.txt>  <actions...>
 */
#include <windows.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define PROTOCOL L"2"
#define DIR_PATH L"C:\\secapture"
#define REQ_PATH DIR_PATH L"\\request-v" PROTOCOL
#define MAX_WINDOWS 256

static HMODULE self_mod;

static BOOL is_edge(void)
{
    wchar_t p[MAX_PATH], *b;
    GetModuleFileNameW(NULL, p, MAX_PATH);
    b = wcsrchr(p, L'\\');
    return _wcsicmp(b ? b + 1 : p, L"Edge.exe") == 0;
}

struct window_list {
    DWORD pid;
    HWND main;
    LONGLONG main_area;
    BOOL main_title;
    HWND w[MAX_WINDOWS];
    int n;
};

static BOOL CALLBACK collect_windows(HWND h, LPARAM lp)
{
    struct window_list *l = (struct window_list *)lp;
    DWORD pid;
    RECT r;
    wchar_t title[64];
    LONGLONG area;
    BOOL se;

    GetWindowThreadProcessId(h, &pid);
    if (pid != l->pid || !IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h, &r)) return TRUE;
    if (r.right <= r.left || r.bottom <= r.top) return TRUE;
    if (l->n < MAX_WINDOWS) l->w[l->n++] = h;

    area = (LONGLONG)(r.right - r.left) * (r.bottom - r.top);
    title[0] = 0;
    GetWindowTextW(h, title, 64);
    se = wcsncmp(title, L"Solid Edge", 10) == 0;
    if ((se && !l->main_title) || (se == l->main_title && area > l->main_area)) {
        l->main = h;
        l->main_area = area;
        l->main_title = se;
    }
    return TRUE;
}

static void find_windows(struct window_list *l)
{
    ZeroMemory(l, sizeof(*l));
    l->pid = GetCurrentProcessId();
    EnumWindows(collect_windows, (LPARAM)l);
}

static void write_error(const wchar_t *dest, const char *text)
{
    wchar_t p[MAX_PATH + 8];
    HANDLE f;
    DWORD w;
    wsprintfW(p, L"%s.err", dest);
    f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, text, lstrlenA(text), &w, NULL);
    CloseHandle(f);
}

static void copy_window(HDC dst_dc, HWND h, int ox, int oy, BOOL print)
{
    RECT r;
    int w, hh;
    GetWindowRect(h, &r);
    w = r.right - r.left;
    hh = r.bottom - r.top;
    if (print) {
        HDC dc = CreateCompatibleDC(dst_dc);
        HBITMAP bm = CreateCompatibleBitmap(dst_dc, w, hh);
        HGDIOBJ old = SelectObject(dc, bm);
        if (PrintWindow(h, dc, 2) || PrintWindow(h, dc, 0))
            BitBlt(dst_dc, r.left - ox, r.top - oy, w, hh, dc, 0, 0, SRCCOPY);
        SelectObject(dc, old);
        DeleteObject(bm);
        DeleteDC(dc);
    } else {
        HDC dc = GetWindowDC(h);
        if (dc) {
            BitBlt(dst_dc, r.left - ox, r.top - oy, w, hh, dc, 0, 0, SRCCOPY | CAPTUREBLT);
            ReleaseDC(h, dc);
        }
    }
}

static void capture(const wchar_t *dest, BOOL print)
{
    struct window_list l;
    RECT rc, r;
    int w, h, i, y;
    BITMAPINFO bi;
    void *bits = NULL;
    HDC scr, mem;
    HBITMAP dib;
    HGDIOBJ old;
    BITMAPFILEHEADER fh;
    wchar_t tmp[MAX_PATH + 8];
    HANDLE f;
    DWORD written;

    find_windows(&l);
    if (!l.main) { write_error(dest, "no visible window in Edge.exe"); return; }
    GetWindowRect(l.main, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    scr = GetDC(NULL);
    mem = CreateCompatibleDC(scr);
    dib = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, scr);
    if (!dib || !bits) { DeleteDC(mem); write_error(dest, "CreateDIBSection failed"); return; }
    old = SelectObject(mem, dib);
    PatBlt(mem, 0, 0, w, h, BLACKNESS);

    copy_window(mem, l.main, rc.left, rc.top, print);
    for (i = l.n - 1; i >= 0; i--) {
        if (l.w[i] == l.main) continue;
        GetWindowRect(l.w[i], &r);
        if (r.right <= rc.left || r.left >= rc.right || r.bottom <= rc.top || r.top >= rc.bottom) continue;
        copy_window(mem, l.w[i], rc.left, rc.top, print);
    }
    GdiFlush();

    for (y = 0; y < w * h; y++) ((BYTE *)bits)[y * 4 + 3] = 255;

    ZeroMemory(&fh, sizeof(fh));
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + (DWORD)w * h * 4;
    wsprintfW(tmp, L"%s.tmp", dest);
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        write_error(dest, "target file not writable");
    } else {
        WriteFile(f, &fh, sizeof(fh), &written, NULL);
        WriteFile(f, &bi.bmiHeader, sizeof(BITMAPINFOHEADER), &written, NULL);
        WriteFile(f, bits, (DWORD)w * h * 4, &written, NULL);
        CloseHandle(f);
        MoveFileExW(tmp, dest, MOVEFILE_REPLACE_EXISTING);
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
}

struct log_buf { char text[8192]; int n; };

static void note(struct log_buf *p, const char *fmt, ...)
{
    va_list ap;
    if (p->n >= (int)sizeof(p->text) - 256) return;
    va_start(ap, fmt);
    p->n += wvsprintfA(p->text + p->n, fmt, ap);
    va_end(ap);
    p->text[p->n++] = '\n';
    p->text[p->n] = 0;
}

static WORD key_vk(const char *t)
{
    static const struct { const char *n; WORD vk; } names[] = {
        {"esc", VK_ESCAPE}, {"escape", VK_ESCAPE}, {"enter", VK_RETURN}, {"return", VK_RETURN},
        {"tab", VK_TAB}, {"space", VK_SPACE}, {"backspace", VK_BACK},
        {"delete", VK_DELETE}, {"del", VK_DELETE}, {"insert", VK_INSERT},
        {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
        {"home", VK_HOME}, {"end", VK_END}, {"pgup", VK_PRIOR}, {"pgdn", VK_NEXT},
        {"ctrl", VK_CONTROL}, {"control", VK_CONTROL}, {"shift", VK_SHIFT},
        {"alt", VK_MENU}, {"win", VK_LWIN}, {"apps", VK_APPS}, {"menu", VK_APPS},
    };
    unsigned i;
    if ((t[0] == 'f' || t[0] == 'F') && t[1] >= '1' && t[1] <= '9') {
        int n = atoi(t + 1);
        if (n >= 1 && n <= 24) return (WORD)(VK_F1 + n - 1);
    }
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (_stricmp(t, names[i].n) == 0) return names[i].vk;
    if (t[0] && !t[1]) {
        SHORT v = VkKeyScanA(t[0]);
        if (v != -1) return (WORD)(v & 0xff);
    }
    return 0;
}

struct target_info { HWND main; RECT rc; DWORD gui_thread; };

static HWND window_under(POINT pt)
{
    HWND h = WindowFromPoint(pt), k;
    while (h) {
        POINT c = pt;
        ScreenToClient(h, &c);
        k = ChildWindowFromPointEx(h, c, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
        if (!k || k == h) break;
        h = k;
    }
    return h;
}

static void mouse_post(struct log_buf *p, POINT pt, UINT msg, WPARAM wp)
{
    HWND h = window_under(pt);
    POINT c = pt;
    char cls[64] = "";
    if (!h) { note(p, "  post: no window at %d,%d", pt.x, pt.y); return; }
    ScreenToClient(h, &c);
    GetClassNameA(h, cls, sizeof(cls));
    PostMessageW(h, msg, wp, MAKELPARAM(c.x, c.y));
    note(p, "  post 0x%04x to %p (%s) client %d,%d", msg, (void *)h, cls, c.x, c.y);
}

static void mouse_sendinput(struct log_buf *p, POINT pt, DWORD flags)
{
    INPUT in;
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    ZeroMemory(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = MulDiv(pt.x - vx, 65535, vw > 1 ? vw - 1 : 1);
    in.mi.dy = MulDiv(pt.y - vy, 65535, vh > 1 ? vh - 1 : 1);
    in.mi.dwFlags = flags | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    if (SendInput(1, &in, sizeof(INPUT)) != 1)
        note(p, "  SendInput failed (%lu)", GetLastError());
}

static void mouse_action(struct log_buf *p, BOOL post, POINT pt, const char *op, const char *btn)
{
    int t = !btn || !*btn || !_stricmp(btn, "left") ? 0 : (!_stricmp(btn, "right")) ? 1 : 2;
    static const DWORD si_down[] = { MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN };
    static const DWORD si_up[] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
    static const UINT wm_down[] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN };
    static const UINT wm_up[] = { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP };
    static const UINT wm_dbl[] = { WM_LBUTTONDBLCLK, WM_RBUTTONDBLCLK, WM_MBUTTONDBLCLK };
    static const WPARAM mk[] = { MK_LBUTTON, MK_RBUTTON, MK_MBUTTON };
    if (!strcmp(op, "move")) {
        if (post) mouse_post(p, pt, WM_MOUSEMOVE, 0); else { SetCursorPos(pt.x, pt.y); mouse_sendinput(p, pt, 0); }
    } else if (!strcmp(op, "down")) {
        if (post) mouse_post(p, pt, wm_down[t], mk[t]); else mouse_sendinput(p, pt, si_down[t]);
    } else if (!strcmp(op, "up")) {
        if (post) mouse_post(p, pt, wm_up[t], 0); else mouse_sendinput(p, pt, si_up[t]);
    } else if (!strcmp(op, "click")) {
        mouse_action(p, post, pt, "move", btn); Sleep(30);
        mouse_action(p, post, pt, "down", btn); Sleep(60);
        mouse_action(p, post, pt, "up", btn);
        if (post && t == 1) {
            HWND h = window_under(pt);
            if (h) { PostMessageW(h, WM_CONTEXTMENU, (WPARAM)h, MAKELPARAM(pt.x, pt.y)); note(p, "  post WM_CONTEXTMENU to %p", (void *)h); }
        }
    } else if (!strcmp(op, "dblclick")) {
        if (post) {
            mouse_post(p, pt, wm_down[t], mk[t]); mouse_post(p, pt, wm_up[t], 0);
            mouse_post(p, pt, wm_dbl[t], mk[t]); mouse_post(p, pt, wm_up[t], 0);
        } else {
            mouse_action(p, post, pt, "click", btn); Sleep(40); mouse_action(p, post, pt, "click", btn);
        }
    }
}

static void send_keys(struct log_buf *p, BOOL post, struct target_info *z, char *combo)
{
    WORD vks[8];
    int n = 0, i;
    char *part = strtok(combo, "+");
    while (part && n < 8) {
        WORD vk = key_vk(part);
        if (!vk) { note(p, "error: unknown key %s", part); return; }
        vks[n++] = vk;
        part = strtok(NULL, "+");
    }
    if (post) {
        GUITHREADINFO gi;
        HWND h;
        ZeroMemory(&gi, sizeof(gi));
        gi.cbSize = sizeof(gi);
        GetGUIThreadInfo(z->gui_thread, &gi);
        h = gi.hwndFocus ? gi.hwndFocus : (gi.hwndActive ? gi.hwndActive : z->main);
        for (i = 0; i < n; i++)
            PostMessageW(h, vks[i] == VK_MENU ? WM_SYSKEYDOWN : WM_KEYDOWN, vks[i], 1 | (MapVirtualKeyW(vks[i], 0) << 16));
        for (i = n - 1; i >= 0; i--)
            PostMessageW(h, vks[i] == VK_MENU ? WM_SYSKEYUP : WM_KEYUP, vks[i], 1 | (MapVirtualKeyW(vks[i], 0) << 16) | 0xC0000000);
        note(p, "  post %d key(s) to focus window %p", n, (void *)h);
    } else {
        INPUT in[16];
        ZeroMemory(in, sizeof(in));
        for (i = 0; i < n; i++) {
            in[i].type = INPUT_KEYBOARD; in[i].ki.wVk = vks[i]; in[i].ki.wScan = (WORD)MapVirtualKeyW(vks[i], 0);
            in[2 * n - 1 - i].type = INPUT_KEYBOARD; in[2 * n - 1 - i].ki.wVk = vks[i];
            in[2 * n - 1 - i].ki.wScan = in[i].ki.wScan; in[2 * n - 1 - i].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        if (SendInput(2 * n, in, sizeof(INPUT)) != (UINT)(2 * n)) note(p, "  SendInput failed (%lu)", GetLastError());
    }
}

static void type_text(struct log_buf *p, BOOL post, struct target_info *z, const char *utf8)
{
    wchar_t w[512];
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, 512) - 1, i;
    if (post) {
        GUITHREADINFO gi;
        HWND h;
        ZeroMemory(&gi, sizeof(gi));
        gi.cbSize = sizeof(gi);
        GetGUIThreadInfo(z->gui_thread, &gi);
        h = gi.hwndFocus ? gi.hwndFocus : z->main;
        for (i = 0; i < n; i++) PostMessageW(h, WM_CHAR, w[i], 1);
        note(p, "  post %d char(s) to %p", n, (void *)h);
    } else {
        for (i = 0; i < n; i++) {
            INPUT in[2];
            ZeroMemory(in, sizeof(in));
            in[0].type = in[1].type = INPUT_KEYBOARD;
            in[0].ki.wScan = in[1].ki.wScan = w[i];
            in[0].ki.dwFlags = KEYEVENTF_UNICODE;
            in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
            Sleep(10);
        }
    }
}

static void handle_input(char *lines, const wchar_t *result_path)
{
    struct log_buf *p = (struct log_buf *)calloc(1, sizeof(struct log_buf));
    struct window_list l;
    struct target_info z;
    BOOL post;
    char *line, *next;
    HANDLE f;
    DWORD w;

    find_windows(&l);
    ZeroMemory(&z, sizeof(z));
    z.main = l.main;
    if (!l.main) { note(p, "error: no visible window in Edge.exe"); goto done; }
    GetWindowRect(l.main, &z.rc);
    z.gui_thread = GetWindowThreadProcessId(l.main, NULL);

    next = strchr(lines, '\n');
    if (next) *next++ = 0;
    lines[strcspn(lines, "\r")] = 0;
    post = !strcmp(lines, "post");
    note(p, "method %s, main window %p at %ld,%ld", post ? "post" : "sendinput", (void *)l.main, z.rc.left, z.rc.top);
    for (line = next; line && *line; line = next) {
        char cmd[16] = "", a1[256] = "";
        int x1 = 0, y1 = 0, x2 = 0, y2 = 0, n;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        line[strcspn(line, "\r")] = 0;
        if (!*line) continue;
        note(p, "> %s", line);
        if (!strncmp(line, "text ", 5)) { type_text(p, post, &z, line + 5); continue; }
        n = sscanf(line, "%15s", cmd);
        if (n < 1) continue;
        if (!strcmp(cmd, "wait")) { Sleep(atoi(line + 5)); continue; }
        if (!strcmp(cmd, "key")) { char k[128]; if (sscanf(line + 4, "%127s", k) == 1) send_keys(p, post, &z, k); continue; }
        if (!strcmp(cmd, "drag")) {
            POINT a, b;
            int i;
            n = sscanf(line + 5, "%d %d %d %d %255s", &x1, &y1, &x2, &y2, a1);
            if (n < 4) { note(p, "error: drag x1 y1 x2 y2 [button]"); continue; }
            a.x = z.rc.left + x1; a.y = z.rc.top + y1; b.x = z.rc.left + x2; b.y = z.rc.top + y2;
            mouse_action(p, post, a, "move", a1); Sleep(30);
            mouse_action(p, post, a, "down", a1); Sleep(60);
            for (i = 1; i <= 15; i++) {
                POINT m;
                m.x = a.x + MulDiv(b.x - a.x, i, 15); m.y = a.y + MulDiv(b.y - a.y, i, 15);
                if (post) mouse_post(p, m, WM_MOUSEMOVE, n >= 5 && !_stricmp(a1, "right") ? MK_RBUTTON : MK_LBUTTON);
                else mouse_sendinput(p, m, 0);
                Sleep(20);
            }
            mouse_action(p, post, b, "up", a1);
            continue;
        }
        n = sscanf(line + strlen(cmd), "%d %d %255s", &x1, &y1, a1);
        if (n < 2) { note(p, "error: %s requires x y", cmd); continue; }
        {
            POINT pt;
            pt.x = z.rc.left + x1; pt.y = z.rc.top + y1;
            if (!strcmp(cmd, "move") || !strcmp(cmd, "click") || !strcmp(cmd, "dblclick") ||
                !strcmp(cmd, "down") || !strcmp(cmd, "up")) {
                HWND h = window_under(pt);
                char cls[64] = "";
                if (h) GetClassNameA(h, cls, sizeof(cls));
                note(p, "  screen %ld,%ld, window underneath %p (%s)", pt.x, pt.y, (void *)h, cls);
                mouse_action(p, post, pt, cmd, n >= 3 ? a1 : NULL);
            } else note(p, "error: unknown action %s", cmd);
        }
    }
    note(p, "ok");
done:
    {
        wchar_t tmp[MAX_PATH + 8];
        wsprintfW(tmp, L"%s.tmp", result_path);
        f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, p->text, p->n, &w, NULL);
            CloseHandle(f);
            MoveFileExW(tmp, result_path, MOVEFILE_REPLACE_EXISTING);
        }
    }
    free(p);
}

#define MAX_REQ_BYTES (4u * 1024u * 1024u)

static DWORD WINAPI watcher(LPVOID unused)
{
    HANDLE notify;
    DWORD last_req_tick = GetTickCount();
    wchar_t dest[MAX_PATH];
    (void)unused;
    CreateDirectoryW(DIR_PATH, NULL);
    notify = FindFirstChangeNotificationW(DIR_PATH, FALSE,
                                          FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
    for (;;) {
        HANDLE f;
        LARGE_INTEGER fsz;
        char *buf = NULL;
        DWORD total = 0, chunk = 0;
        char *kind, *line2, *line3;
        if (GetFileAttributesW(REQ_PATH) == INVALID_FILE_ATTRIBUTES) {
            DWORD wait_ms = ((GetTickCount() - last_req_tick) < 2000) ? 25 : 200;
            if (notify != INVALID_HANDLE_VALUE) {
                if (WaitForSingleObject(notify, wait_ms) == WAIT_OBJECT_0)
                    FindNextChangeNotification(notify);
            } else {
                Sleep(wait_ms);
            }
            continue;
        }
        f = CreateFileW(REQ_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            Sleep(10);
            continue;
        }
        if (!GetFileSizeEx(f, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > (LONGLONG)MAX_REQ_BYTES) {
            CloseHandle(f);
            DeleteFileW(REQ_PATH);
            continue;
        }
        buf = (char *)malloc((size_t)fsz.QuadPart + 1);
        if (!buf) {
            CloseHandle(f);
            Sleep(25);
            continue;
        }
        while (total < (DWORD)fsz.QuadPart) {
            if (!ReadFile(f, buf + total, (DWORD)fsz.QuadPart - total, &chunk, NULL) || chunk == 0)
                break;
            total += chunk;
        }
        CloseHandle(f);
        DeleteFileW(REQ_PATH);
        last_req_tick = GetTickCount();
        buf[total] = 0;
        kind = buf;
        if (!(line2 = strchr(kind, '\n'))) { free(buf); continue; }
        *line2++ = 0;
        kind[strcspn(kind, "\r")] = 0;
        if (!(line3 = strchr(line2, '\n'))) { free(buf); continue; }
        *line3++ = 0;
        {
            char *rest = strchr(line3, '\n');
            if (rest) *rest++ = 0; else rest = line3 + strlen(line3);
            line3[strcspn(line3, "\r")] = 0;
            if (!MultiByteToWideChar(CP_UTF8, 0, line3, -1, dest, MAX_PATH)) { free(buf); continue; }
            if (!strcmp(kind, "image")) {
                capture(dest, strncmp(line2, "print", 5) == 0);
            } else if (!strcmp(kind, "input")) {
                size_t lm = strcspn(line2, "\r");
                memmove(rest - lm - 1, line2, lm);
                rest[-1] = '\n';
                handle_input(rest - lm - 1, dest);
            }
        }
        free(buf);
    }
    if (notify != INVALID_HANDLE_VALUE) FindCloseChangeNotification(notify);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        self_mod = inst;
        if (!is_edge()) return TRUE;
        DisableThreadLibraryCalls(inst);
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)DllMain, &self_mod);
        CloseHandle(CreateThread(NULL, 0, watcher, NULL, 0, NULL));
    }
    return TRUE;
}
