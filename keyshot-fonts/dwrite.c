/* dwrite.dll for KeyShot: passes everything to Wine's DirectWrite and corrects the size letters are drawn at.
 *
 * Qt draws text on a Retina screen by asking DirectWrite for a small letter (9 px) and a transform that enlarges it
 * (2.5x). Wine fits the outline to the pixel grid of the small size first and enlarges it afterwards, so a stem that
 * moved by half a pixel ends up more than a pixel off: "Rend er", "Works paces". Windows fits it to the final size.
 * Here the letter is requested at a large size with a transform that shrinks it, which gives the same final size
 * without the visible shift. See docs/keyshot-fonts.md.
 */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite_2.h>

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

__declspec(dllexport) HRESULT WINAPI DWriteCreateFactory(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown **factory)
{
    static SRWLOCK lock = SRWLOCK_INIT;
    static create_factory_fn real_create_factory;
    WCHAR path[MAX_PATH + 16];
    HMODULE module;
    HRESULT hr;
    UINT len;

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
