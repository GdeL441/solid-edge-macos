/* Draws a line of text the way Qt 6.6 does on a 2.5x screen (one letter at a time, small size plus transform) and
 * measures how far each letter's left edge is from where its outline says it should be.
 *   text_test.exe <font.ttf> <text> <px> <scale> <max-error-px> [<out.pgm>]
 * Exit code 0 when every letter is within <max-error-px>.
 */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite_2.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 900
#define H 80
static BYTE image[H][W];

#define CHECK(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { \
    printf("FAIL %s: %08lx\n", #call, (unsigned long)hr_); return 2; } } while (0)

int main(int argc, char **argv)
{
    IDWriteFactory2 *factory;
    IDWriteFontFile *file;
    IDWriteFontFace *face;
    DWRITE_FONT_METRICS fm;
    WCHAR path[MAX_PATH], mod[MAX_PATH];
    float px, scale, limit, worst = 0, x = 8;
    const char *c;

    if (argc < 6) return 2;
    MultiByteToWideChar(CP_ACP, 0, argv[1], -1, path, MAX_PATH);
    px = atof(argv[3]); scale = atof(argv[4]); limit = atof(argv[5]);

    CHECK(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory2, (IUnknown **)&factory));
    GetModuleFileNameW(GetModuleHandleW(L"dwrite.dll"), mod, MAX_PATH);
    CHECK(IDWriteFactory2_CreateFontFileReference(factory, path, NULL, &file));
    CHECK(IDWriteFactory2_CreateFontFace(factory, DWRITE_FONT_FACE_TYPE_TRUETYPE, 1, &file, 0,
        DWRITE_FONT_SIMULATIONS_NONE, &face));
    IDWriteFontFace_GetMetrics(face, &fm);

    for (c = argv[2]; *c; c++) {
        UINT32 cp = (BYTE)*c;
        UINT16 glyph;
        DWRITE_GLYPH_METRICS gm;
        DWRITE_GLYPH_OFFSET offset = {0, 0};
        DWRITE_GLYPH_RUN run = {0};
        float zero = 0, sub = floorf((x - floorf(x)) * 4) / 4, unit = px * scale / fm.designUnitsPerEm;
        DWRITE_MATRIX m = {scale, 0, 0, scale, sub, 0};
        IDWriteGlyphRunAnalysis *analysis;
        RECT r;

        CHECK(IDWriteFontFace_GetGlyphIndices(face, &cp, 1, &glyph));
        CHECK(IDWriteFontFace_GetDesignGlyphMetrics(face, &glyph, 1, &gm, FALSE));
        run.fontFace = face;
        run.fontEmSize = px;
        run.glyphCount = 1;
        run.glyphIndices = &glyph;
        run.glyphAdvances = &zero;
        run.glyphOffsets = &offset;
        CHECK(IDWriteFactory2_CreateGlyphRunAnalysis(factory, &run, &m, DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL,
            DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DEFAULT, DWRITE_TEXT_ANTIALIAS_MODE_CLEARTYPE,
            0, 0, &analysis));
        CHECK(IDWriteGlyphRunAnalysis_GetAlphaTextureBounds(analysis, DWRITE_TEXTURE_CLEARTYPE_3x1, &r));
        if (!IsRectEmpty(&r)) {
            int w = r.right - r.left, h = r.bottom - r.top, i, j;
            float ink = 0, sum = 0, want, err;
            BYTE *bits = malloc(w * h * 3);

            CHECK(IDWriteGlyphRunAnalysis_CreateAlphaTexture(analysis, DWRITE_TEXTURE_CLEARTYPE_3x1, &r, bits, w * h * 3));
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
                int X = (int)floorf(x) + r.left + i, Y = 52 + r.top + j;
                BYTE v = bits[(j * w + i) * 3];
                if (X >= 0 && X < W && Y >= 0 && Y < H && v > image[Y][X]) image[Y][X] = v;
            }
            /* Left ink edge to a fraction of a pixel: coverage of the strongest row in the first columns */
            for (j = 0; j < h; j++) {
                float edge = 0;
                for (i = 0; i < w && bits[(j * w + i) * 3] < 128; i++) edge += 1 - bits[(j * w + i) * 3] / 255.0f;
                if (i < w && (!ink || edge < sum)) { sum = edge; ink = 1; }
            }
            want = gm.leftSideBearing * unit;
            err = r.left + sum - want;
            printf("%c%+.2f ", *c, err);
            if (fabsf(err) > worst) worst = fabsf(err);
            free(bits);
        }
        IDWriteGlyphRunAnalysis_Release(analysis);
        x += gm.advanceWidth * unit;
    }
    printf("\n%s: largest shift %.2f px (limit %.2f), %ls\n", worst <= limit ? "PASS" : "FAIL", worst, limit, mod);
    if (argc > 6) {
        FILE *f = fopen(argv[6], "wb");
        fprintf(f, "P5\n%d %d\n255\n", W, H);
        fwrite(image, 1, sizeof(image), f);
        fclose(f);
    }
    return worst <= limit ? 0 : 1;
}
