/* Checks embedded pictures, clip paths and shared gradients in SVG icons (patch 0010), drawn the way Solid Edge draws its icon strips:
 * a WIC bitmap render target, DrawSvgDocument(), EndDraw().
 *
 *   ./run-svg-test.sh
 *
 * With file arguments ("out.rgba strip.svg") it writes that strip at twice its size as raw premultiplied BGRA. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wincodec.h>
#include <d2d1.h>

/* mingw-w64 has no d2d1_3.h: the two methods of ID2D1DeviceContext5 by their place in the interface */
DEFINE_GUID(IID_ID2D1DeviceContext5_, 0x7836d248, 0x68cc, 0x4df6, 0xb9, 0xe8, 0xde, 0x99, 0x1b, 0xf6, 0x2e, 0xb7);
typedef HRESULT (STDMETHODCALLTYPE *create_svg_document_fn)(IUnknown *, IStream *, D2D1_SIZE_F, IUnknown **);
typedef void (STDMETHODCALLTYPE *draw_svg_document_fn)(IUnknown *, IUnknown *);
#define SLOT(obj, n) ((*(void ***)(obj))[n])
#define CREATE_SVG_DOCUMENT 115
#define DRAW_SVG_DOCUMENT 116

/* 2x2 PNG: red, green / blue, half-transparent white */
#define PNG "data:image/png;base64," PNG_DATA
#define PNG_DATA "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAGUlEQVR4nAXBAQ0AAAjAINwsbvILImlH4h4/gAaBNbRWFQAAAABJRU5ErkJggg=="

/* Seven icons of 16x16: a picture; a clipped picture; the picture through <use>, turned by 90 degrees; a clipped shape
 * with a clip path inside another; shapes under and over a picture; a gradient from top to bottom that takes over
 * y1, y2, units and colours from another one; a half-transparent gradient */
static const char strip[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" viewBox=\"0 0 112 16\">\n"
    "<defs>\n"
    "<image id=\"pic\" width=\"16\" height=\"16\" xlink:href=\"" PNG "\"/>\n"
    "<clipPath id=\"left\"><rect x=\"16\" width=\"8\" height=\"16\" style=\"fill: none; stroke-width: 0px;\"/></clipPath>\n"
    "<clipPath id=\"mid\"><rect x=\"52\" width=\"8\" height=\"16\"/></clipPath>\n"
    "<clipPath id=\"top\"><path d=\"M48,0h16v8h-16z\"/></clipPath>\n"
    "<linearGradient id=\"down\" x1=\"0\" y1=\"7\" x2=\"0\" y2=\"9\" gradientUnits=\"userSpaceOnUse\">"
    "<stop offset=\"0\" stop-color=\"#ff0000\"/><stop offset=\"1\" stop-color=\"#0000ff\"/></linearGradient>\n"
    "<linearGradient id=\"moved\" x1=\"88\" x2=\"88\" xlink:href=\"#down\"/>\n"
    "</defs>\n"
    "<image width=\"16\" height=\"16\" xlink:href=\"" PNG "\"/>\n"
    "<g clip-path=\"url(#left)\"><image width=\"64\" height=\"64\" transform=\"translate(16 0) scale(.25)\""
    " xlink:href=\"" PNG "\"/></g>\n"
    "<use transform=\"translate(48 0) rotate(90)\" xlink:href=\"#pic\"/>\n"
    "<g style=\"clip-path: url(#mid);\"><g clip-path=\"url(#top)\">"
    "<rect x=\"40\" y=\"-10\" width=\"40\" height=\"40\" fill=\"#0000ff\"/></g></g>\n"
    "<rect x=\"64\" width=\"16\" height=\"16\" fill=\"#ffff00\"/>\n"
    "<image x=\"64\" width=\"16\" height=\"16\" xlink:href=\"" PNG "\"/>\n"
    "<rect x=\"78\" y=\"14\" width=\"2\" height=\"2\" fill=\"#000000\"/>\n"
    "<rect x=\"80\" width=\"16\" height=\"16\" fill=\"url(#moved)\"/>\n"
    "<rect x=\"96\" width=\"16\" height=\"16\" style=\"fill: url(#down); fill-opacity: .5;\"/>\n"
    "</svg>\n";

/* centre of a quarter of an icon in the drawing at twice the size, and its premultiplied ARGB */
static const struct { const char *what; int icon, x, y; DWORD argb; } checks[] =
{
    {"picture, top left", 0, 6, 6, 0xffff0000}, {"picture, top right", 0, 26, 6, 0xff00ff00},
    {"picture, bottom left", 0, 6, 26, 0xff0000ff}, {"picture, bottom right", 0, 26, 26, 0x80808080},
    {"clipped picture, inside", 1, 4, 4, 0xffff0000}, {"clipped picture, inside", 1, 4, 28, 0xff0000ff},
    {"clipped picture, outside", 1, 26, 6, 0},
    {"<use>, turned, top right", 2, 26, 6, 0xffff0000}, {"<use>, turned, bottom right", 2, 26, 26, 0xff00ff00},
    {"<use>, turned, top left", 2, 6, 6, 0xff0000ff},
    {"clipped shape, inside", 3, 16, 6, 0xff0000ff}, {"clipped shape, below", 3, 16, 26, 0},
    {"clipped shape, left", 3, 2, 6, 0}, {"clipped shape, right", 3, 29, 6, 0},
    {"shape under a picture", 4, 6, 6, 0xffff0000}, {"seen through it", 4, 25, 25, 0xffffff80},
    {"shape over a picture", 4, 30, 30, 0xff000000},
    {"shared gradient, top", 5, 16, 4, 0xffff0000}, {"shared gradient, bottom", 5, 16, 28, 0xff0000ff},
    {"half-transparent gradient", 6, 16, 4, 0x80800000},
};

static ID2D1Factory *factory;
static IWICImagingFactory *wic;

static DWORD *draw(const char *svg, size_t len, UINT w, UINT h)
{
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, len);
    D2D1_RENDER_TARGET_PROPERTIES props = {0};
    IUnknown *dc = NULL, *doc = NULL;
    ID2D1RenderTarget *rt = NULL;
    IWICBitmap *bitmap = NULL;
    D2D1_SIZE_F size = {w, h};
    IStream *stream = NULL;
    DWORD *pixels = NULL;
    HRESULT hr;

    memcpy(GlobalLock(mem), svg, len);
    GlobalUnlock(mem);
    CreateStreamOnHGlobal(mem, TRUE, &stream);
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    hr = IWICImagingFactory_CreateBitmap(wic, w, h, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap);
    if (SUCCEEDED(hr)) hr = ID2D1Factory_CreateWicBitmapRenderTarget(factory, bitmap, &props, &rt);
    if (SUCCEEDED(hr)) hr = ID2D1RenderTarget_QueryInterface(rt, &IID_ID2D1DeviceContext5_, (void **)&dc);
    if (SUCCEEDED(hr)) hr = ((create_svg_document_fn)SLOT(dc, CREATE_SVG_DOCUMENT))(dc, stream, size, &doc);
    if (SUCCEEDED(hr))
    {
        ID2D1RenderTarget_BeginDraw(rt);
        ((draw_svg_document_fn)SLOT(dc, DRAW_SVG_DOCUMENT))(dc, doc);
        hr = ID2D1RenderTarget_EndDraw(rt, NULL, NULL);
    }
    if (SUCCEEDED(hr) && (pixels = malloc(w * h * 4)))
        hr = IWICBitmap_CopyPixels(bitmap, NULL, w * 4, w * h * 4, (BYTE *)pixels);
    if (FAILED(hr)) printf("drawing failed, hr %#lx\n", hr);
    if (doc) IUnknown_Release(doc);
    if (dc) IUnknown_Release(dc);
    if (rt) ID2D1RenderTarget_Release(rt);
    if (bitmap) IWICBitmap_Release(bitmap);
    if (stream) IStream_Release(stream);
    return pixels;
}

static int save_file(const char *in, const char *out)
{
    double x, y, w = 0, h = 0;
    DWORD *pixels, dims[2];
    const char *box;
    char *text;
    long len;
    FILE *f;

    if (!(f = fopen(in, "rb"))) return 1;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    rewind(f);
    text = calloc(1, len + 1);
    fread(text, 1, len, f);
    fclose(f);
    if (!(box = strstr(text, "viewBox=\"")) || sscanf(box + 9, "%lf %lf %lf %lf", &x, &y, &w, &h) != 4) return 1;
    dims[0] = 2 * (DWORD)(w + 0.999);
    dims[1] = 2 * (DWORD)(h + 0.999);
    if (!(pixels = draw(text, len, dims[0], dims[1])) || !(f = fopen(out, "wb"))) return 1;
    fwrite(dims, 4, 2, f);
    fwrite(pixels, 4, dims[0] * dims[1], f);
    fclose(f);
    free(pixels);
    free(text);
    return 0;
}

int main(int argc, char **argv)
{
    int i, c, failed = 0;
    DWORD *pixels;

    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitialize(NULL);
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
            (void **)&wic)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory)))
    {
        printf("no WIC or Direct2D\n");
        return 2;
    }
    for (i = 1; i + 1 < argc; i += 2)
        if (save_file(argv[i + 1], argv[i])) printf("cannot draw %s\n", argv[i + 1]);
    if (argc > 1) return 0;

    /* twice: the second time comes from the cache of drawn icons */
    for (i = 0; i < 2; i++)
    {
        if (!(pixels = draw(strip, sizeof(strip) - 1, 224, 32))) return 1;
        for (c = 0; c < (int)ARRAYSIZE(checks); c++)
        {
            DWORD got = pixels[checks[c].y * 224 + checks[c].icon * 32 + checks[c].x], want = checks[c].argb;
            int b, off = 0;
            for (b = 0; b < 32; b += 8) off = max(off, abs((int)(got >> b & 255) - (int)(want >> b & 255)));
            if (off > 2) failed++;
            printf("%s  %-30s %08lx, expected %08lx\n", off > 2 ? "FAIL" : "ok  ", checks[c].what, got, want);
        }
        free(pixels);
    }
    printf("RESULT: %s (%d failures)\n", failed ? "FAIL" : "PASS", failed);
    return failed != 0;
}
