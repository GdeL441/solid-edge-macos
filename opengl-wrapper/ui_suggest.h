/* The list under the "Type to find tools" box has the text size of the box (docs/ui-idle.md).
 *
 * The list is Wine's autocomplete (shell32). It takes its font from WM_GETFONT of the edit control, but the box is a rich
 * edit control, which has character formats instead and answers 0. So the list was drawn in the System font: small, bold and
 * the same size at any DPI. Every time the list is about to show, shell32 asks it for the height of a row; before that, give
 * it a font made from the format of the text in the box, and the row height that goes with it. */
#ifndef UI_SUGGEST_H
#define UI_SUGGEST_H

#include <windows.h>
#include <richedit.h>
#include <stdio.h>
#include "ui_idle.h"

#define UI_SUGGEST_CHARS 32         /* the list is at least this many average characters wide: tool names are longer than the box */

static struct
{
    LRESULT (WINAPI *send)(HWND, UINT, WPARAM, LPARAM);
    BOOL (WINAPI *pos)(HWND, HWND, int, int, int, int, UINT);
    BOOL on, log;
    DWORD tid;                      /* the thread of the lists; others are left alone */
    HFONT font;                     /* made from: */
    LOGFONTW lf;
    int row, width;
} ui_suggest = { .on = TRUE };

/* The font of the text at the caret of a rich edit control. */
static BOOL ui_suggest_format(HWND edit, LOGFONTW *lf)
{
    WCHAR cls[16];
    CHARFORMAT2W cf;
    HDC hdc;

    if (!edit || !GetClassNameW(edit, cls, ARRAYSIZE(cls)) || _wcsnicmp(cls, L"RichEdit", 8)) return FALSE;
    memset(&cf, 0, sizeof(cf));
    cf.cbSize = sizeof(cf);
    SendMessageW(edit, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    if (cf.yHeight <= 0 || !cf.szFaceName[0]) return FALSE;
    memset(lf, 0, sizeof(*lf));
    hdc = GetDC(edit);
    lf->lfHeight = -MulDiv(cf.yHeight, GetDeviceCaps(hdc, LOGPIXELSY), 1440);
    ReleaseDC(edit, hdc);
    lf->lfWeight = cf.dwEffects & CFE_BOLD ? FW_BOLD : cf.wWeight ? cf.wWeight : FW_NORMAL;
    lf->lfItalic = (cf.dwEffects & CFE_ITALIC) != 0;
    lf->lfCharSet = DEFAULT_CHARSET;
    lf->lfQuality = DEFAULT_QUALITY;
    lstrcpynW(lf->lfFaceName, cf.szFaceName, LF_FACESIZE);
    return TRUE;
}

static void ui_suggest_font(HWND list)
{
    HFONT now = (HFONT)ui_suggest.send(list, WM_GETFONT, 0, 0), font, old;
    LONG style = GetWindowLongW(list, GWL_STYLE);
    TEXTMETRICW tm;
    LOGFONTW lf;
    HDC hdc;

    if ((now && now != ui_suggest.font) || !(style & LBS_OWNERDRAWFIXED) || !(style & LBS_NODATA)) return;
    if (ui_suggest.tid && ui_suggest.tid != GetCurrentThreadId()) return;
    if (!ui_suggest_format(GetFocus(), &lf)) return;
    if (!ui_suggest.font || memcmp(&lf, &ui_suggest.lf, sizeof(lf)))
    {
        if (!(font = CreateFontIndirectW(&lf))) return;
        hdc = GetDC(list);
        old = SelectObject(hdc, font);
        GetTextMetricsW(hdc, &tm);
        SelectObject(hdc, old);
        ReleaseDC(list, hdc);
        /* The font before this one is not deleted: another list may still have it. There is one per text size. */
        ui_suggest.tid = GetCurrentThreadId();
        ui_suggest.font = font;
        ui_suggest.lf = lf;
        ui_suggest.row = tm.tmHeight;
        ui_suggest.width = UI_SUGGEST_CHARS * tm.tmAveCharWidth;
        if (ui_suggest.log) fprintf(stderr, "ui   list of found tools: %d pixel font, rows of %ld\n", (int)-lf.lfHeight, tm.tmHeight);
    }
    if (now == ui_suggest.font) return;
    ui_suggest.send(list, WM_SETFONT, (WPARAM)ui_suggest.font, FALSE);
    ui_suggest.send(list, LB_SETITEMHEIGHT, 0, ui_suggest.row);
}

static LRESULT WINAPI ui_suggest_SendMessageW(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == LB_GETITEMHEIGHT && ui_suggest.on) ui_suggest_font(hwnd);
    return ui_suggest.send(hwnd, msg, wp, lp);
}

/* The list is as wide as the box; make it wide enough for the names, and keep it on the screen. */
static BOOL WINAPI ui_suggest_SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    HWND list;
    if ((flags & SWP_SHOWWINDOW) && !(flags & (SWP_NOSIZE | SWP_NOMOVE)) && ui_suggest.on && ui_suggest.font &&
        ui_suggest.tid == GetCurrentThreadId() && (list = GetWindow(hwnd, GW_CHILD)) &&
        (HFONT)ui_suggest.send(list, WM_GETFONT, 0, 0) == ui_suggest.font)
    {
        int want = ui_suggest.width + GetSystemMetrics(SM_CXVSCROLL);
        MONITORINFO mi = { sizeof(mi) };
        POINT at = { x, y };
        if (cx < want && GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi))
        {
            if (x + want > mi.rcMonitor.right) x = max(mi.rcMonitor.left, min(x, mi.rcMonitor.right - want));
            cx = want;
        }
    }
    return ui_suggest.pos(hwnd, after, x, y, cx, cy, flags);
}

static void ui_suggest_patch(HMODULE shell)
{
    HMODULE usr = GetModuleHandleW(L"user32.dll");
    if (!shell || !usr || ui_suggest.send) return;
    ui_suggest.pos = (void *)GetProcAddress(usr, "SetWindowPos");
    ui_suggest.send = (void *)GetProcAddress(usr, "SendMessageW");
    if (!ui_suggest.pos || !ui_suggest.send) return;
    ui_patch_import(shell, "user32.dll", "SendMessageW", (void *)ui_suggest_SendMessageW);
    ui_patch_import(shell, "user32.dll", "SetWindowPos", (void *)ui_suggest_SetWindowPos);
}

#endif
