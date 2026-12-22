/*
 * Tests the PFD_DRAW_TO_BITMAP emulation as required by Solid Edge: memory DC with a 64x64 DIB section,
 * ChoosePixelFormat(PFD_DRAW_TO_BITMAP|PFD_SUPPORT_OPENGL|PFD_GENERIC_FORMAT), SetPixelFormat, wglCreateContext,
 * wglMakeCurrent, drawing, glFlush – afterwards the pixels must be present in the bitmap.
 * Output: OK/FAIL per step, exit code 0 on success.
 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { int ok_ = !!(cond); printf("%s: ", ok_ ? "OK    " : "FAIL  "); printf(__VA_ARGS__); printf("\n"); if (!ok_) failures++; } while (0)

int main(void)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 64, 64, 1, 32, BI_RGB } };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1 }, got;
    unsigned char *bits = NULL;
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    HGLRC rc;
    int fmt;

    CHECK(hdc && bmp && bits, "memory DC %p with DIB section %p", (void *)hdc, (void *)bmp);
    SelectObject(hdc, bmp);
    memset(bits, 0x11, 64 * 64 * 4);

    pfd.dwFlags = PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    /* like Solid Edge: nVersion 0, Accum 64, 2 aux buffers */
    pfd.nVersion = 0;
    pfd.cAccumBits = 64;
    pfd.cAuxBuffers = 2;
    fmt = ChoosePixelFormat(hdc, &pfd);
    CHECK(fmt > 0, "ChoosePixelFormat(PFD_DRAW_TO_BITMAP, nVersion 0, Accum 64, Aux 2) = %d", fmt);
    memset(&got, 0, sizeof(got));
    DescribePixelFormat(hdc, fmt, sizeof(got), &got);
    CHECK(got.dwFlags & PFD_DRAW_TO_BITMAP, "DescribePixelFormat reports DRAW_TO_BITMAP (flags %#lx)", (unsigned long)got.dwFlags);
    CHECK(SetPixelFormat(hdc, fmt, &pfd), "SetPixelFormat");
    CHECK(GetPixelFormat(hdc) == fmt, "GetPixelFormat = %d", GetPixelFormat(hdc));
    CHECK(SetPixelFormat(hdc, fmt, &pfd), "second SetPixelFormat with same format");

    rc = wglCreateContext(hdc);
    CHECK(rc != NULL, "wglCreateContext = %p", (void *)rc);
    CHECK(wglMakeCurrent(hdc, rc), "wglMakeCurrent");
    CHECK(wglGetCurrentDC() == hdc, "wglGetCurrentDC returns the memory DC");
    printf("        GL_RENDERER = %s\n        GL_VERSION  = %s\n",
           (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));

    /* red on the left, a green rectangle at top-right (GL: origin at bottom-left) */
    glViewport(0, 0, 64, 64);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 64, 0, 64, -1, 1);
    glColor3f(0.0f, 1.0f, 0.0f);
    glBegin(GL_QUADS);
    glVertex2f(32, 32); glVertex2f(64, 32); glVertex2f(64, 64); glVertex2f(32, 64);
    glEnd();
    glFlush();

    /* DIB is bottom-up: row 0 = bottom. Pixel (8,8) red, (48,48) green. BGRA. */
    {
        unsigned char *u = bits + (8 * 64 + 8) * 4, *o = bits + (48 * 64 + 48) * 4;
        CHECK(u[2] > 200 && u[1] < 50 && u[0] < 50, "bottom-left pixel red (B=%d G=%d R=%d)", u[0], u[1], u[2]);
        CHECK(o[1] > 200 && o[2] < 50 && o[0] < 50, "top-right pixel green (B=%d G=%d R=%d)", o[0], o[1], o[2]);
    }

    /* Copy bitmap via BitBlt into a second memory DC – this is how Solid Edge displays the result */
    {
        HDC dst = CreateCompatibleDC(NULL);
        HBITMAP dst_bmp = CreateCompatibleBitmap(GetDC(NULL), 64, 64);
        COLORREF c;
        SelectObject(dst, dst_bmp);
        BitBlt(dst, 0, 0, 64, 64, hdc, 0, 0, SRCCOPY);
        c = GetPixel(dst, 48, 15);   /* GDI: origin at top-left -> (48,15) is inside the green area */
        CHECK(GetGValue(c) > 200 && GetRValue(c) < 50, "BitBlt result green (R=%d G=%d B=%d)", GetRValue(c), GetGValue(c), GetBValue(c));
        DeleteDC(dst);
        DeleteObject(dst_bmp);
    }

    /* Finding 1: GDI 1 px vertical lines at all x mod 4 columns must survive lazy memdc strip hashing.
     * Put each column in its own 16-row strip so changing x mod 4 = 0/1 cannot mask a missed hash at 2/3. */
    {
        int col, y;
        for (col = 0; col < 4; col++)
        {
            int x = 16 + col;
            int y0 = col * 16;
            unsigned char *p;
            wglMakeCurrent(NULL, NULL);
            for (y = y0 + 2; y < y0 + 14; y++)
            {
                unsigned char *q = bits + (y * 64 + x) * 4;
                q[0] = q[1] = q[2] = q[3] = 255;
            }
            CHECK(wglMakeCurrent(hdc, rc), "wglMakeCurrent after GDI 1px line at x=%d (mod 4=%d)", x, col);
            glColor3f(0.0f, 1.0f, 1.0f);
            glBegin(GL_QUADS);
            glVertex2f(0, 0); glVertex2f(4, 0); glVertex2f(4, 4); glVertex2f(0, 4);
            glEnd();
            glFlush();
            p = bits + ((y0 + 8) * 64 + x) * 4;
            CHECK(p[0] > 200 && p[1] > 200 && p[2] > 200,
                  "1px line at x=%d (mod 4=%d) survives GL pass (B=%d G=%d R=%d)", x, col, p[0], p[1], p[2]);
        }
        /* Clear those 4 white line pixels back to the red/green background so buffer-region tests see clean state. */
        glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glColor3f(0.0f, 1.0f, 0.0f);
        glBegin(GL_QUADS);
        glVertex2f(32, 32); glVertex2f(64, 32); glVertex2f(64, 64); glVertex2f(32, 64);
        glEnd();
        glFlush();
    }

    /* Finding 1: odd-width (65x64) DIB last column must survive lazy memdc strip hashing. */
    {
        BITMAPINFO obmi = { { sizeof(BITMAPINFOHEADER), 65, 64, 1, 32, BI_RGB } };
        PIXELFORMATDESCRIPTOR opfd = { sizeof(opfd), 1 };
        unsigned char *obits = NULL;
        HDC ohdc = CreateCompatibleDC(NULL);
        HBITMAP obmp = CreateDIBSection(ohdc, &obmi, DIB_RGB_COLORS, (void **)&obits, NULL, 0);
        HGLRC orc = NULL;
        int ofmt;
        wglMakeCurrent(NULL, NULL);
        if (ohdc && obmp && obits)
        {
            SelectObject(ohdc, obmp);
            opfd.dwFlags = PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT;
            opfd.iPixelType = PFD_TYPE_RGBA;
            opfd.cColorBits = 32;
            opfd.cDepthBits = 24;
            opfd.cStencilBits = 8;
            ofmt = ChoosePixelFormat(ohdc, &opfd);
            if (ofmt > 0 && SetPixelFormat(ohdc, ofmt, &opfd) && (orc = wglCreateContext(ohdc)) && wglMakeCurrent(ohdc, orc))
            {
                unsigned char *lastp = obits + (32 * 65 + 64) * 4;
                glViewport(0, 0, 65, 64);
                glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glOrtho(0, 65, 0, 64, -1, 1);
                glFlush();
                wglMakeCurrent(NULL, NULL);
                lastp[0] = lastp[1] = lastp[2] = lastp[3] = 255;
                wglMakeCurrent(ohdc, orc);
                glColor3f(1.0f, 0.0f, 0.0f);
                glBegin(GL_QUADS);
                glVertex2f(0, 0); glVertex2f(4, 0); glVertex2f(4, 4); glVertex2f(0, 4);
                glEnd();
                glFlush();
                CHECK(lastp[0] > 200 && lastp[1] > 200 && lastp[2] > 200,
                      "odd-width 65x64 last column (64,32) survives GL pass (B=%d G=%d R=%d)", lastp[0], lastp[1], lastp[2]);
                wglMakeCurrent(NULL, NULL);
            }
            else
                CHECK(0, "odd-width 65x64 context setup");
        }
        else
            CHECK(0, "odd-width 65x64 DIB setup");
        if (orc) wglDeleteContext(orc);
        if (obmp) DeleteObject(obmp);
        if (ohdc) DeleteDC(ohdc);
        CHECK(wglMakeCurrent(hdc, rc), "wglMakeCurrent restored to main 64x64 DIB");
        glViewport(0, 0, 64, 64);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0, 64, 0, 64, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
    }

    /* ---- Buffer Regions (GL_KTX_buffer_region and WGL_ARB_buffer_region) ---- */
    {
        typedef GLuint (APIENTRY *NEW)(GLenum);
        typedef void (APIENTRY *READ)(GLuint, GLint, GLint, GLsizei, GLsizei);
        typedef void (APIENTRY *DRAW)(GLuint, GLint, GLint, GLsizei, GLsizei, GLint, GLint);
        typedef void (APIENTRY *DEL)(GLuint);
        typedef HANDLE (WINAPI *WCREATE)(HDC, int, UINT);
        typedef BOOL (WINAPI *WSAVE)(HANDLE, int, int, int, int);
        typedef BOOL (WINAPI *WRESTORE)(HANDLE, int, int, int, int, int, int);
        typedef VOID (WINAPI *WDEL)(HANDLE);
        NEW pNew = (NEW)wglGetProcAddress("glNewBufferRegion");
        READ pRead = (READ)wglGetProcAddress("glReadBufferRegion");
        DRAW pDraw = (DRAW)wglGetProcAddress("glDrawBufferRegionEXT");
        DEL pDel = (DEL)wglGetProcAddress("glDeleteBufferRegion");
        WCREATE wCreate = (WCREATE)wglGetProcAddress("wglCreateBufferRegionARB");
        WSAVE wSave = (WSAVE)wglGetProcAddress("wglSaveBufferRegionARB");
        WRESTORE wRestore = (WRESTORE)wglGetProcAddress("wglRestoreBufferRegionARB");
        WDEL wDel = (WDEL)wglGetProcAddress("wglDeleteBufferRegionARB");
        const char *ext = (const char *)glGetString(GL_EXTENSIONS);
        CHECK(pNew && pRead && pDraw && pDel, "glNew/Read/Draw/DeleteBufferRegion present");
        CHECK(wCreate && wSave && wRestore && wDel, "wglCreate/Save/Restore/DeleteBufferRegionARB present");
        CHECK(ext && strstr(ext, "GL_KTX_buffer_region"), "GL_EXTENSIONS contains GL_KTX_buffer_region");

        if (pNew && pRead && pDraw && pDel)
        {
            GLuint id = pNew(1 /* KTX_BACK_REGION */);
            unsigned char *u = bits + (8 * 64 + 8) * 4, *o = bits + (48 * 64 + 48) * 4;
            CHECK(id != 0, "glNewBufferRegion(KTX_BACK) = %u", id);
            pRead(id, 0, 0, 64, 64);                     /* save red/green */
            glClearColor(0.0f, 0.0f, 1.0f, 1.0f);        /* all blue */
            glClear(GL_COLOR_BUFFER_BIT);
            pDraw(id, 0, 0, 32, 32, 0, 0);               /* restore bottom-left only */
            glFlush();
            CHECK(u[2] > 200 && u[0] < 50, "KTX: bottom-left red again (B=%d G=%d R=%d)", u[0], u[1], u[2]);
            CHECK(o[0] > 200 && o[1] < 50, "KTX: top-right still blue, not restored (B=%d G=%d R=%d)", o[0], o[1], o[2]);
            /* Finding 3: buffer region restore followed by a scissored GL draw must not lose the restored region. */
            glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            pDraw(id, 0, 0, 32, 32, 0, 0);
            glEnable(GL_SCISSOR_TEST);
            glScissor(48, 48, 16, 16);
            glColor3f(1.0f, 1.0f, 0.0f);
            glBegin(GL_QUADS);
            glVertex2f(48, 48); glVertex2f(64, 48); glVertex2f(64, 64); glVertex2f(48, 64);
            glEnd();
            glDisable(GL_SCISSOR_TEST);
            glFlush();
            CHECK(u[2] > 200 && u[0] < 50, "KTX+scissor: bottom-left red preserved (B=%d G=%d R=%d)", u[0], u[1], u[2]);
            pDraw(id, 32, 32, 32, 32, 32, 32);          /* restore top-right */
            glFlush();
            CHECK(o[1] > 200 && o[2] < 50, "KTX: top-right green again (B=%d G=%d R=%d)", o[0], o[1], o[2]);
            pDraw(id, 32, 32, 16, 16, 0, 0);            /* shifted: green piece to bottom-left */
            glFlush();
            CHECK(u[1] > 200 && u[2] < 50, "KTX: shifted rectangle green (B=%d G=%d R=%d)", u[0], u[1], u[2]);
            pDel(id);
        }
        if (wCreate && wSave && wRestore && wDel)
        {
            HANDLE h = wCreate(hdc, 0, 0x2 /* WGL_BACK_COLOR_BUFFER_BIT_ARB */);
            unsigned char *o = bits + (48 * 64 + 48) * 4;
            CHECK(h != NULL, "wglCreateBufferRegionARB = %p", h);
            CHECK(wSave(h, 0, 0, 64, 64), "wglSaveBufferRegionARB");
            glClearColor(1.0f, 1.0f, 0.0f, 1.0f);       /* yellow */
            glClear(GL_COLOR_BUFFER_BIT);
            CHECK(wRestore(h, 32, 32, 32, 32, 32, 32), "wglRestoreBufferRegionARB");
            glFlush();
            CHECK(o[1] > 200 && o[2] < 50, "WGL: top-right green again (B=%d G=%d R=%d)", o[0], o[1], o[2]);
            wDel(h);
        }
    }

    /* wglUseFontOutlinesW as used for view-cube labels (Visual 0x1f590d: per character, WGL_FONT_POLYGONS) */
    {
        HFONT f = CreateFontW(-48, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, 0,
                              ANTIALIASED_QUALITY, 0, L"Tahoma");
        HFONT old_font = SelectObject(hdc, f);
        GLYPHMETRICSFLOAT gmf[2];
        GLuint base = glGenLists(2);
        int k, filled_px = 0, outline_px = 0;

        memset(gmf, 0, sizeof(gmf));
        CHECK(wglUseFontOutlinesW(hdc, L'W', 1, base, 0.0f, 0.1f, WGL_FONT_POLYGONS, &gmf[0]),
               "wglUseFontOutlinesW('W', WGL_FONT_POLYGONS)");
        CHECK(gmf[0].gmfCellIncX > 0.3f && gmf[0].gmfBlackBoxY > 0.3f,
               "GLYPHMETRICSFLOAT: CellIncX %.3f, BlackBox %.3f x %.3f", gmf[0].gmfCellIncX, gmf[0].gmfBlackBoxX,
               gmf[0].gmfBlackBoxY);
        CHECK(wglUseFontOutlinesW(hdc, L'W', 1, base + 1, 0.0f, 0.0f, WGL_FONT_LINES, &gmf[1]),
               "wglUseFontOutlinesW('W', WGL_FONT_LINES)");

        for (k = 0; k < 2; k++)
        {
            int i, n = 0;
            glViewport(0, 0, 64, 64);
            glDisable(GL_DEPTH_TEST);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glOrtho(-0.05, 1.05, -0.2, 0.9, -1, 1);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glColor3f(1.0f, 1.0f, 1.0f);
            glCallList(base + k);
            glFlush();
            for (i = 0; i < 64 * 64; i++)
                if (bits[i * 4] > 128 || bits[i * 4 + 1] > 128 || bits[i * 4 + 2] > 128) n++;
            if (k == 0) filled_px = n; else outline_px = n;
        }
        CHECK(filled_px > 150, "'W' drawn as filled polygon: %d bright pixels out of 4096", filled_px);
        CHECK(outline_px > 40 && outline_px < filled_px, "'W' drawn as outline: %d bright pixels", outline_px);
        /* 'E' (and 'W') vs GDI: same size (1 em = 64 pixels), baseline 6 pixels above the bottom edge.
         * Overlap (intersection/union) must be high; a mis-tessellated glyph (triangle) will fail. */
        {
            /* Solid Edge (Visual 0x1da2d6): CreateFontW(-12, …, FW_NORMAL, …, OUT_TT_PRECIS, ANTIALIASED_QUALITY, <name>) */
            static const WCHAR chars[] = { L'E', L'W', L'F', L'H', L'B', L'O', L'R', L'A' };
            static const WCHAR *const names[] = { L"Arial", L"Tahoma" };
            static const int weights[] = { FW_NORMAL, FW_BOLD };
            static unsigned char mask[64 * 64];
            int z, nf, ng;
            for (nf = 0; nf < 2; nf++)
            for (ng = 0; ng < 2; ng++)
            {
            WCHAR chosen[64] = L"?";
            HFONT g = CreateFontW(-64, 0, 0, 0, weights[ng], 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, 0,
                                  NONANTIALIASED_QUALITY, 0, names[nf]);
            HFONT v0 = SelectObject(hdc, g);
            GetTextFaceW(hdc, 64, chosen);
            SelectObject(hdc, v0);
            printf("        Font %ls %d -> %ls\n", names[nf], weights[ng], chosen);
            for (z = 0; z < (int)(sizeof(chars) / sizeof(chars[0])); z++)
            {
                GLuint list = glGenLists(1);
                GLYPHMETRICSFLOAT m;
                int i, matched = 0, total = 0;
                HFONT prev_font = SelectObject(hdc, g);
                CHECK(wglUseFontOutlinesW(hdc, chars[z], 1, list, 0.0f, 0.0f, WGL_FONT_POLYGONS, &m),
                       "wglUseFontOutlinesW('%c')", (char)chars[z]);
                glViewport(0, 0, 64, 64);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glOrtho(0, 1, 0, 1, -1, 1);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glTranslated(0.0, 6.0 / 64, 0.0);
                glColor3f(1.0f, 1.0f, 1.0f);
                glCallList(list);
                glFlush();
                for (i = 0; i < 64 * 64; i++) mask[i] = bits[i * 4 + 1] > 128;
                /* GDI reference in the same DIB (bottom-up: GL row 0 = memory row 0 = GDI y 63) */
                memset(bits, 0, 64 * 64 * 4);
                GdiFlush();
                SetTextColor(hdc, RGB(255, 255, 255));
                SetBkMode(hdc, TRANSPARENT);
                SetTextAlign(hdc, TA_BASELINE | TA_LEFT);
                TextOutW(hdc, 0, 64 - 6, &chars[z], 1);
                GdiFlush();
                {
                    /* Match with 1-pixel tolerance (GDI rasterizes hinted, GL unhinted): a set pixel
                     * counts as matched if any pixel in the 3x3 neighborhood of the other mask is set. */
                    static unsigned char ref[64 * 64];
                    int x, y, dx, dy;
                    for (i = 0; i < 64 * 64; i++) ref[i] = bits[i * 4 + 1] > 128;
                    for (y = 0; y < 64; y++)
                        for (x = 0; x < 64; x++)
                        {
                            int a = mask[y * 64 + x], b = ref[y * 64 + x], na = 0, nb = 0;
                            if (!a && !b) continue;
                            for (dy = -1; dy <= 1; dy++)
                                for (dx = -1; dx <= 1; dx++)
                                {
                                    int xx = x + dx, yy = y + dy;
                                    if (xx < 0 || yy < 0 || xx > 63 || yy > 63) continue;
                                    na |= mask[yy * 64 + xx];
                                    nb |= ref[yy * 64 + xx];
                                }
                            total++;
                            if ((a ? nb : 1) && (b ? na : 1)) matched++;
                        }
                }
                CHECK(total > 0 && matched * 100 >= total * 90,
                       "%ls %d '%c' matches GDI (±1 pixel): %d of %d pixels", names[nf], weights[ng], (char)chars[z], matched, total);
                SelectObject(hdc, prev_font);
                glDeleteLists(list, 1);
            }
            DeleteObject(g);
            }
        }
        glDeleteLists(base, 2);
        DeleteObject(SelectObject(hdc, old_font));
    }

    wglMakeCurrent(NULL, NULL);
    CHECK(wglDeleteContext(rc), "wglDeleteContext");
    DeleteObject(bmp);
    DeleteDC(hdc);

    printf("%s (%d failures)\n", failures ? "RESULT: FAIL" : "RESULT: OK", failures);
    return failures ? 1 : 0;
}
