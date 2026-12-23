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

    /* Single-pixel mutations at non-97-aligned offsets (indices 1, 50, 96, 98) must survive lazy memdc hashing. */
    {
        static const int px_idx[] = { 1, 50, 96, 98 };
        int k;
        for (k = 0; k < 4; k++)
        {
            int idx = px_idx[k];
            int py = idx / 64, px = idx % 64;
            unsigned char *p = bits + idx * 4;
            wglMakeCurrent(NULL, NULL);
            p[0] = 250; p[1] = 240; p[2] = 230; p[3] = 255;
            CHECK(wglMakeCurrent(hdc, rc), "wglMakeCurrent after single-pixel mutation idx=%d (%d,%d)", idx, px, py);
            glEnable(GL_SCISSOR_TEST);
            glScissor(32, 32, 8, 8);
            glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
            glFlush();
            CHECK(p[0] > 220 && p[1] > 210 && p[2] > 200,
                  "non-97-aligned pixel idx=%d (%d,%d) survives GL pass (B=%d G=%d R=%d)", idx, px, py, p[0], p[1], p[2]);
        }
    }

    /* Multi-tile 2D partial upload & scissored non-zero (x, y) readback on a 128x128 DIB (2x4 tiles of 64x32). */
    {
        BITMAPINFO tbmi = { { sizeof(BITMAPINFOHEADER), 128, 128, 1, 32, BI_RGB } };
        PIXELFORMATDESCRIPTOR tpfd = { sizeof(tpfd), 1 };
        unsigned char *tbits = NULL;
        HDC thdc = CreateCompatibleDC(NULL);
        HBITMAP tbmp = CreateDIBSection(thdc, &tbmi, DIB_RGB_COLORS, (void **)&tbits, NULL, 0);
        HGLRC trc = NULL;
        int tfmt;
        wglMakeCurrent(NULL, NULL);
        if (thdc && tbmp && tbits)
        {
            SelectObject(thdc, tbmp);
            tpfd.dwFlags = PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT;
            tpfd.iPixelType = PFD_TYPE_RGBA;
            tpfd.cColorBits = 32;
            tpfd.cDepthBits = 24;
            tpfd.cStencilBits = 8;
            tfmt = ChoosePixelFormat(thdc, &tpfd);
            if (tfmt > 0 && SetPixelFormat(thdc, tfmt, &tpfd) && (trc = wglCreateContext(thdc)) && wglMakeCurrent(thdc, trc))
            {
                int i, v_bad = 0, h_bad = 0, g_bad = 0, bg_bad = 0;
                glViewport(0, 0, 128, 128);
                glClearColor(0.0f, 0.0f, 0.25f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glFlush();
                wglMakeCurrent(NULL, NULL);
                /* 1px vertical line at x=20 spanning all 4 tile rows, 1px horizontal line at y=90 spanning both tile columns */
                for (i = 0; i < 128; i++)
                {
                    unsigned char *vp = tbits + (i * 128 + 20) * 4;
                    unsigned char *hp = tbits + (90 * 128 + i) * 4;
                    vp[0] = 255; vp[1] = 255; vp[2] = 0; vp[3] = 255;
                    hp[0] = 0; hp[1] = 255; hp[2] = 255; hp[3] = 255;
                }
                wglMakeCurrent(thdc, trc);
                glEnable(GL_SCISSOR_TEST);
                glScissor(70, 40, 24, 20);
                glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                glFlush();
                for (i = 0; i < 128; i++)
                {
                    unsigned char *vp = tbits + (i * 128 + 20) * 4;
                    unsigned char *hp = tbits + (90 * 128 + i) * 4;
                    if (i != 90 && (vp[0] < 200 || vp[1] < 200 || vp[2] > 50)) v_bad++;
                    if (i != 20 && (hp[1] < 200 || hp[2] < 200 || hp[0] > 50)) h_bad++;
                }
                for (i = 40; i < 60; i++)
                {
                    int x;
                    for (x = 70; x < 94; x++)
                    {
                        unsigned char *gp = tbits + (i * 128 + x) * 4;
                        if (gp[2] < 200 || gp[0] > 50 || gp[1] > 50) g_bad++;
                    }
                }
                {
                    unsigned char *outp = tbits + (45 * 128 + 68) * 4;
                    if (outp[0] < 40 || outp[0] > 90 || outp[2] > 30) bg_bad++;
                }
                CHECK(v_bad == 0 && h_bad == 0 && g_bad == 0 && bg_bad == 0,
                      "128x128 multi-tile 2D upload + scissor(70,40,24,20) (v_bad=%d h_bad=%d g_bad=%d bg_bad=%d)",
                      v_bad, h_bad, g_bad, bg_bad);
                wglMakeCurrent(NULL, NULL);
            }
            else
                CHECK(0, "128x128 multi-tile context setup");
        }
        else
            CHECK(0, "128x128 multi-tile DIB setup");
        if (trc) wglDeleteContext(trc);
        if (tbmp) DeleteObject(tbmp);
        if (thdc) DeleteDC(thdc);
        CHECK(wglMakeCurrent(hdc, rc), "wglMakeCurrent restored after 128x128 multi-tile test");
        glViewport(0, 0, 64, 64);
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

    /* ---- Window tests: Test A (fast_hilite stencil -> GL_TEXTURE_RECTANGLE) & Test B (fast_bufregion state) ---- */
    {
        WNDCLASSW wc;
        HWND hw;
        HDC wdc;
        HGLRC wrc;
        PIXELFORMATDESCRIPTOR wpfd;
        int wfmt;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"MemDcGlHiliteTest";
        RegisterClassW(&wc);
        hw = CreateWindowExW(0, wc.lpszClassName, L"hilite", WS_POPUP, 0, 0, 256, 256, NULL, NULL, wc.hInstance, NULL);
        wdc = hw ? GetDC(hw) : NULL;
        memset(&wpfd, 0, sizeof(wpfd));
        wpfd.nSize = sizeof(wpfd);
        wpfd.nVersion = 1;
        wpfd.dwFlags = PFD_SUPPORT_OPENGL | PFD_DRAW_TO_WINDOW | PFD_DOUBLEBUFFER;
        wpfd.iPixelType = PFD_TYPE_RGBA;
        wpfd.cColorBits = 32;
        wpfd.cDepthBits = 24;
        wpfd.cStencilBits = 8;
        wfmt = wdc ? ChoosePixelFormat(wdc, &wpfd) : 0;
        if (wfmt && SetPixelFormat(wdc, wfmt, &wpfd) && (wrc = wglCreateContext(wdc)) && wglMakeCurrent(wdc, wrc))
        {
            typedef void (APIENTRY *p_GenFB)(GLsizei, GLuint *);
            typedef void (APIENTRY *p_DelFB)(GLsizei, const GLuint *);
            typedef void (APIENTRY *p_BindFB)(GLenum, GLuint);
            typedef void (APIENTRY *p_FBTex)(GLenum, GLenum, GLenum, GLuint, GLint);
            typedef void (APIENTRY *p_SMaskSep)(GLenum, GLuint);
            typedef GLuint (APIENTRY *p_NewBR)(GLenum);
            typedef void (APIENTRY *p_DelBR)(GLuint);
            typedef void (APIENTRY *p_ReadBR)(GLuint, GLint, GLint, GLsizei, GLsizei);
            typedef void (APIENTRY *p_DrawBR)(GLuint, GLint, GLint, GLsizei, GLsizei, GLint, GLint);
            p_GenFB fn_GenFB = (void *)wglGetProcAddress("glGenFramebuffers");
            p_DelFB fn_DelFB = (void *)wglGetProcAddress("glDeleteFramebuffers");
            p_BindFB fn_BindFB = (void *)wglGetProcAddress("glBindFramebuffer");
            p_FBTex fn_FBTex = (void *)wglGetProcAddress("glFramebufferTexture2D");
            p_SMaskSep fn_SMaskSep = (void *)wglGetProcAddress("glStencilMaskSeparate");
            p_NewBR fn_NewBR = (void *)wglGetProcAddress("glNewBufferRegion");
            p_DelBR fn_DelBR = (void *)wglGetProcAddress("glDeleteBufferRegion");
            p_ReadBR fn_ReadBR = (void *)wglGetProcAddress("glReadBufferRegion");
            p_DrawBR fn_DrawBR = (void *)wglGetProcAddress("glDrawBufferRegionEXT");

            /* Test A: stencil -> GL_TEXTURE_RECTANGLE GL_RED + state preservation + glCopyTexImage2D reuse */
            if (fn_GenFB && fn_DelFB && fn_BindFB && fn_FBTex)
            {
                unsigned char *sbuf = calloc(256 * 256, 1);
                unsigned char *rbuf = calloc(256 * 256 * 4, 1);
                GLuint tex = 0, copy_tex = 0, rfb = 0;
                GLboolean cm[4] = { 0 };
                GLint prog = -1, dfb = -1, smf = 0, smb = 0;
                int vals[4] = { 1, 7, 128, 255 };
                int qx[4] = { 16, 160, 16, 160 };
                int qy[4] = { 16, 16, 160, 160 };
                int i;

                glViewport(0, 0, 256, 256);
                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glOrtho(0, 256, 0, 256, -1, 1);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
                glClearStencil(0);
                glStencilMask(0xFF);
                glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                glEnable(GL_STENCIL_TEST);
                glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
                for (i = 0; i < 4; i++)
                {
                    glStencilFunc(GL_ALWAYS, vals[i], 0xFF);
                    glRectf((GLfloat)qx[i], (GLfloat)qy[i], (GLfloat)(qx[i] + 80), (GLfloat)(qy[i] + 80));
                }
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                /* Set distinctive state that fast_hilite must preserve */
                glEnable(GL_SCISSOR_TEST);
                glScissor(10, 10, 120, 120);
                glEnable(GL_BLEND);
                glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
                while (glGetError() != GL_NO_ERROR) {}

                glGenTextures(1, &tex);
                glBindTexture(0x84F5 /* GL_TEXTURE_RECTANGLE */, tex);
                glReadPixels(0, 0, 256, 256, 0x1901 /* GL_STENCIL_INDEX */, GL_UNSIGNED_BYTE, sbuf);
                glTexImage2D(0x84F5, 0, 0x1903 /* GL_RED */, 256, 256, 0, 0x1903, GL_UNSIGNED_BYTE, sbuf);

                CHECK(glGetError() == GL_NO_ERROR, "fast_hilite: GL_NO_ERROR after stencil->rect");
                glGetBooleanv(GL_COLOR_WRITEMASK, cm);
                glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &prog);
                glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &dfb);
                CHECK(glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_STENCIL_TEST) && glIsEnabled(GL_BLEND),
                      "fast_hilite: preserved scissor/stencil/blend");
                CHECK(cm[0] && !cm[1] && cm[2] && cm[3] && prog == 0 && dfb == 0,
                      "fast_hilite: preserved colorMask/program/drawFBO (%d%d%d%d prog=%d dfb=%d)",
                      cm[0], cm[1], cm[2], cm[3], prog, dfb);

                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_BLEND);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

                fn_GenFB(1, &rfb);
                fn_BindFB(0x8CA8 /* GL_READ_FRAMEBUFFER */, rfb);
                fn_FBTex(0x8CA8, 0x8CE0 /* COLOR_ATT0 */, 0x84F5, tex, 0);
                glReadBuffer(0x8CE0);
                glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, rbuf);
                fn_BindFB(0x8CA8, 0);
                fn_DelFB(1, &rfb);
                CHECK(rbuf[(128 * 256 + 128) * 4] == 0 &&
                      rbuf[(56 * 256 + 56) * 4] == 1 &&
                      rbuf[(56 * 256 + 200) * 4] == 7 &&
                      rbuf[(200 * 256 + 56) * 4] == 128 &&
                      rbuf[(200 * 256 + 200) * 4] == 255,
                      "fast_hilite: exact stencil values (center=%u tl=%u tr=%u bl=%u br=%u)",
                      rbuf[(128 * 256 + 128) * 4], rbuf[(56 * 256 + 56) * 4], rbuf[(56 * 256 + 200) * 4],
                      rbuf[(200 * 256 + 56) * 4], rbuf[(200 * 256 + 200) * 4]);

                /* Repeat with glCopyTexImage2D twice to verify same-size reuse */
                glGenTextures(1, &copy_tex);
                glBindTexture(0x84F5, copy_tex);
                glCopyTexImage2D(0x84F5, 0, GL_RGBA, 0, 0, 256, 256, 0);
                glCopyTexImage2D(0x84F5, 0, GL_RGBA, 0, 0, 256, 256, 0);
                CHECK(glGetError() == GL_NO_ERROR, "fast_hilite: glCopyTexImage2D reuse GL_NO_ERROR");

                glDeleteTextures(1, &copy_tex);
                glDeleteTextures(1, &tex);
                free(sbuf);
                free(rbuf);
                (void)smf; (void)smb;
            }

            /* Test B: fast_bufregion state tracking + glPushAttrib/glPopAttrib invalidation */
            if (fn_NewBR && fn_DelBR && fn_ReadBR && fn_DrawBR)
            {
                GLuint br = fn_NewBR(1 /* KTX_BACK */);
                GLboolean cm[4] = { 0 };
                GLint smf = 0, smb = 0;
                if (br)
                {
                    glDisable(GL_SCISSOR_TEST);
                    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                    glStencilMask(0xFF);
                    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
                    if (fn_SMaskSep) { fn_SMaskSep(GL_FRONT, 0x55); fn_SMaskSep(GL_BACK, 0x33); }
                    else glStencilMask(0x55);
                    glEnable(GL_SCISSOR_TEST);
                    fn_ReadBR(br, 0, 0, 64, 64);
                    fn_DrawBR(br, 0, 0, 64, 64, 0, 0);
                    glGetBooleanv(GL_COLOR_WRITEMASK, cm);
                    glGetIntegerv(GL_STENCIL_WRITEMASK, &smf);
                    glGetIntegerv(0x8CA5 /* GL_STENCIL_BACK_WRITEMASK */, &smb);
                    CHECK(!cm[0] && cm[1] && !cm[2] && cm[3] && glIsEnabled(GL_SCISSOR_TEST) &&
                          (smf & 0xFF) == 0x55 && (fn_SMaskSep ? (smb & 0xFF) == 0x33 : (smb & 0xFF) == 0x55),
                          "fast_bufregion: inner state preserved (cm=%d%d%d%d sc=%d sm=%#x/%#x)",
                          cm[0], cm[1], cm[2], cm[3], glIsEnabled(GL_SCISSOR_TEST), smf & 0xFF, smb & 0xFF);
                    glPopAttrib();
                    fn_DrawBR(br, 0, 0, 64, 64, 0, 0);
                    glGetBooleanv(GL_COLOR_WRITEMASK, cm);
                    glGetIntegerv(GL_STENCIL_WRITEMASK, &smf);
                    CHECK(cm[0] && cm[1] && cm[2] && cm[3] && !glIsEnabled(GL_SCISSOR_TEST) && (smf & 0xFF) == 0xFF &&
                          glGetError() == GL_NO_ERROR,
                          "fast_bufregion: post-PopAttrib state restored (cm=%d%d%d%d sc=%d sm=%#x)",
                          cm[0], cm[1], cm[2], cm[3], glIsEnabled(GL_SCISSOR_TEST), smf & 0xFF);
                    fn_DelBR(br);
                }
            }

            /* Test C: fast_drawpix (BGRA+blend+depthRange, BGR, negative zoom+cull, alpha test, invalid raster pos) */
            {
                unsigned char bgra[16 * 16 * 4];
                unsigned char bgr[16 * 52];
                unsigned char px[4] = { 0 };
                unsigned char p2[4] = { 0 };
                float dz = -1.0f, dz2 = -1.0f;
                int y, x;
                GLenum err;
                PROC p_dp = wglGetProcAddress("glDrawPixels");
                CHECK(p_dp != NULL, "fast_drawpix: wglGetProcAddress(glDrawPixels) non-NULL");

                glViewport(0, 0, 256, 256);
                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_ALPHA_TEST);
                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glPixelZoom(1.0f, 1.0f);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glPixelStorei(GL_PACK_ALIGNMENT, 4);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glOrtho(0, 256, 0, 256, -1, 1);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                while (glGetError() != GL_NO_ERROR) {}

                /* C1: BGRA + GL_BLEND + glDepthRange(0.25, 0.25) + GL_DEPTH_TEST */
                glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
                glClearDepth(0.5);
                glDepthMask(GL_TRUE);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                for (y = 0; y < 16 * 16; y++)
                {
                    bgra[y * 4 + 0] = 0;   /* B */
                    bgra[y * 4 + 1] = 0;   /* G */
                    bgra[y * 4 + 2] = 255; /* R */
                    bgra[y * 4 + 3] = 128; /* A */
                }
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(GL_LESS);
                glDepthRange(0.25, 0.25);
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glRasterPos3d(16.0, 16.0, 0.0);
                glDrawPixels(16, 16, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
                glDepthRange(0.0, 1.0);
                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);
                glReadPixels(24, 24, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                glReadPixels(24, 24, 1, 1, 0x1902 /* GL_DEPTH_COMPONENT */, GL_FLOAT, &dz);
                glReadPixels(40, 40, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p2);
                glReadPixels(40, 40, 1, 1, 0x1902, GL_FLOAT, &dz2);
                err = glGetError();
                CHECK(err == GL_NO_ERROR &&
                      px[0] >= 115 && px[0] <= 140 && px[1] <= 5 && px[2] >= 115 && px[2] <= 140 &&
                      dz > 0.23f && dz < 0.27f && p2[2] >= 250 && dz2 > 0.48f && dz2 < 0.52f,
                      "fast_drawpix C1 BGRA+blend+depthRange: rgba=%u,%u,%u,%u z=%.3f bg=%u,%u,%u z2=%.3f err=%#x",
                      px[0], px[1], px[2], px[3], dz, p2[0], p2[1], p2[2], dz2, err);

                /* C2: GL_BGR with odd width (17x16, stride 52) */
                memset(bgr, 0, sizeof(bgr));
                for (y = 0; y < 16; y++)
                    for (x = 0; x < 17; x++)
                    {
                        bgr[y * 52 + x * 3 + 0] = 32;  /* B */
                        bgr[y * 52 + x * 3 + 1] = 200; /* G */
                        bgr[y * 52 + x * 3 + 2] = 64;  /* R */
                    }
                glRasterPos2i(64, 16);
                glDrawPixels(17, 16, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, bgr);
                glReadPixels(72, 24, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                CHECK(abs((int)px[0] - 64) <= 2 && abs((int)px[1] - 200) <= 2 && abs((int)px[2] - 32) <= 2,
                      "fast_drawpix C2 BGR 17x16: rgba=%u,%u,%u,%u", px[0], px[1], px[2], px[3]);

                /* C3: negative glPixelZoom(1.0f, -1.0f) with GL_CULL_FACE enabled */
                for (y = 0; y < 16; y++)
                    for (x = 0; x < 16; x++)
                    {
                        unsigned char *d = bgra + (y * 16 + x) * 4;
                        d[0] = 0;
                        d[1] = (y < 8) ? 255 : 0;   /* top rows 0..7 green */
                        d[2] = (y < 8) ? 0 : 255;   /* bottom rows 8..15 red */
                        d[3] = 255;
                    }
                glEnable(GL_CULL_FACE);
                glCullFace(GL_BACK);
                glRasterPos2i(128, 64);
                glPixelZoom(1.0f, -1.0f);
                glDrawPixels(16, 16, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
                glPixelZoom(1.0f, 1.0f);
                glDisable(GL_CULL_FACE);
                glReadPixels(136, 60, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                glReadPixels(136, 52, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p2);
                CHECK(px[1] >= 250 && px[0] <= 5 && p2[0] >= 250 && p2[1] <= 5,
                      "fast_drawpix C3 neg zoom+cull: top=%u,%u,%u bot=%u,%u,%u",
                      px[0], px[1], px[2], p2[0], p2[1], p2[2]);

                /* C4: GL_ALPHA_TEST fallback */
                glEnable(GL_SCISSOR_TEST);
                glScissor(160, 16, 16, 16);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                for (y = 0; y < 16; y++)
                    for (x = 0; x < 16; x++)
                    {
                        unsigned char *d = bgra + (y * 16 + x) * 4;
                        d[0] = 0;
                        d[1] = (x < 8) ? 0 : 255;
                        d[2] = 255;
                        d[3] = (x < 8) ? 0 : 255;
                    }
                glEnable(GL_ALPHA_TEST);
                glAlphaFunc(GL_GREATER, 0.5f);
                glRasterPos2i(160, 16);
                glDrawPixels(16, 16, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
                CHECK(glGetError() == GL_NO_ERROR && glIsEnabled(GL_ALPHA_TEST),
                      "fast_drawpix C4 alpha test fallback keeps state and no GL error");
                glDisable(GL_ALPHA_TEST);
                glReadPixels(172, 24, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p2);
                CHECK(p2[0] >= 250 && p2[1] >= 250 && p2[2] <= 5,
                      "fast_drawpix C4 alpha test fallback right half: right=%u,%u,%u",
                      p2[0], p2[1], p2[2]);

                /* C4b: GL_SCISSOR_TEST clips fast_drawpix output */
                glEnable(GL_SCISSOR_TEST);
                glScissor(160, 40, 16, 16);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glScissor(168, 40, 8, 16);
                glRasterPos2i(160, 40);
                glDrawPixels(16, 16, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
                glDisable(GL_SCISSOR_TEST);
                glReadPixels(164, 48, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                glReadPixels(172, 48, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p2);
                CHECK(glGetError() == GL_NO_ERROR && px[0] <= 5 && px[1] <= 5 && px[2] <= 5 &&
                      p2[0] >= 250 && p2[1] >= 250 && p2[2] <= 5,
                      "fast_drawpix C4b scissor clip: left=%u,%u,%u right=%u,%u,%u",
                      px[0], px[1], px[2], p2[0], p2[1], p2[2]);

                /* C5: invalid raster pos is a no-op */
                glEnable(GL_SCISSOR_TEST);
                glScissor(192, 16, 16, 16);
                glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                glRasterPos2i(-500, -500);
                glDrawPixels(16, 16, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, bgra);
                glReadPixels(200, 24, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
                CHECK(glGetError() == GL_NO_ERROR && px[0] >= 250 && px[1] <= 5 && px[2] >= 250,
                      "fast_drawpix C5 invalid rpos: rgba=%u,%u,%u", px[0], px[1], px[2]);
            }

            /* Test D: depth_cache (3 reads same depth, then draw with glDepthMask(TRUE) invalidates) */
            {
                float d1 = -1.0f, d2 = -1.0f, d3 = -1.0f, d4 = -1.0f;
                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_BLEND);
                glDepthMask(GL_TRUE);
                glClearDepth(0.75);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                glReadPixels(100, 100, 1, 1, 0x1902 /* GL_DEPTH_COMPONENT */, GL_FLOAT, &d1);
                glReadPixels(101, 100, 1, 1, 0x1902, GL_FLOAT, &d2);
                glReadPixels(102, 100, 1, 1, 0x1902, GL_FLOAT, &d3);
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(GL_ALWAYS);
                glDepthMask(GL_TRUE);
                glBegin(GL_QUADS);
                glVertex3f(90.0f, 90.0f, 0.5f);
                glVertex3f(120.0f, 90.0f, 0.5f);
                glVertex3f(120.0f, 120.0f, 0.5f);
                glVertex3f(90.0f, 120.0f, 0.5f);
                glEnd();
                glDisable(GL_DEPTH_TEST);
                glReadPixels(102, 100, 1, 1, 0x1902, GL_FLOAT, &d4);
                CHECK(d1 > 0.73f && d1 < 0.77f && d2 > 0.73f && d2 < 0.77f &&
                      d3 > 0.73f && d3 < 0.77f && d4 > 0.23f && d4 < 0.27f &&
                      glGetError() == GL_NO_ERROR,
                      "depth_cache: d1=%.3f d2=%.3f d3=%.3f d4=%.3f", d1, d2, d3, d4);
            }
            wglMakeCurrent(NULL, NULL);
            wglDeleteContext(wrc);
        }
        if (wdc) ReleaseDC(hw, wdc);
        if (hw) DestroyWindow(hw);
    }

    printf("%s (%d failures)\n", failures ? "RESULT: FAIL" : "RESULT: OK", failures);
    return failures ? 1 : 0;
}
