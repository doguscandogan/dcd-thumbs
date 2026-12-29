// DcdThumbsWorker.exe: draws one picture and exits. Started by the DLL with a memory and time limit (see inWorker in
// launch.cpp).
//   PDF, AI      first page, by the PDF engine built into Windows
//   SVG, SVGZ    by resvg (render/)
//   zip          the preview PNG inside Sketch, KRA and ORA files
//   previews     the JPEG or TIFF stored in PSD, EPS, AI and INDD files
#define NOMINMAX
#include <windows.h>
#include <shcore.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <algorithm>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma comment(lib, "shlwapi")
#pragma comment(lib, "windowsapp")

extern "C" {  // render/src/lib.rs
int dcd_svg(const BYTE* data, size_t len, UINT cx, UINT* w, UINT* h, BYTE** out, size_t* outLen);
int dcd_zip_preview(const BYTE* data, size_t len, BYTE** out, size_t* outLen);
}
template <class T>
using Com = winrt::com_ptr<T>;
using winrt::check_hresult;
struct Bad {};

struct Out {
    int* size;
    BYTE* px;
    int cx;
};

static Com<IWICImagingFactory> wic() {
    static Com<IWICImagingFactory> f = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    return f;
}

static void save(IWICBitmapSource* src, const Out& o) {
    UINT w, h;
    check_hresult(src->GetSize(&w, &h));
    UINT cx = (UINT)o.cx, m = std::max({w, h, cx});  // never enlarge
    UINT tw = std::max(1u, (UINT)((UINT64)w * cx / m)), th = std::max(1u, (UINT)((UINT64)h * cx / m));
    // Convert before scaling: 1-bit and palette previews cannot be scaled smoothly as they are.
    Com<IWICFormatConverter> cv;
    Com<IWICBitmapScaler> sc;
    check_hresult(wic()->CreateFormatConverter(cv.put()));
    check_hresult(cv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom));
    check_hresult(wic()->CreateBitmapScaler(sc.put()));
    check_hresult(sc->Initialize(cv.get(), tw, th, WICBitmapInterpolationModeFant));
    check_hresult(sc->CopyPixels(nullptr, tw * 4, tw * th * 4, o.px));
    o.size[0] = (int)tw;
    o.size[1] = (int)th;
}

static Com<IWICBitmapFrameDecode> open(IStream* s, const GUID& format) {
    Com<IWICBitmapDecoder> dec;
    Com<IWICBitmapFrameDecode> fr;
    check_hresult(wic()->CreateDecoder(format, nullptr, dec.put()));
    check_hresult(dec->Initialize(s, WICDecodeMetadataCacheOnDemand));
    check_hresult(dec->GetFrame(0, fr.put()));
    return fr;
}

static Com<IStream> memory(const BYTE* d, size_t n) {
    Com<IStream> s;
    s.attach(SHCreateMemStream(d, (UINT)n));
    if (!s) throw Bad();
    return s;
}

static void pdf(const BYTE* d, size_t n, bool transparent, const Out& o) {
    using namespace winrt::Windows::Data::Pdf;
    using namespace winrt::Windows::Storage::Streams;
    // The engine's threads disturb each other while they decode JPEG 2000: a picture is missing, or the engine hangs.
    // On two logical processors that almost never happens. On one, the engine hangs now and then.
    static const char jpx[] = "JPXDecode";
    if (std::search(d, d + n, jpx, jpx + 9) != d + n)
        SetProcessAffinityMask(GetCurrentProcess(), (DWORD_PTR)3 << (GetCurrentProcessorNumber() & ~1u));
    IRandomAccessStream ras{nullptr};
    check_hresult(CreateRandomAccessStreamOverStream(memory(d, n).get(), BSOS_DEFAULT,
                                                     winrt::guid_of<IRandomAccessStream>(), winrt::put_abi(ras)));
    PdfDocument doc = PdfDocument::LoadFromStreamAsync(ras).get();
    if (!doc.PageCount()) throw Bad();
    PdfPage page = doc.GetPage(0);
    auto size = page.Size();
    float m = std::max(size.Width, size.Height);
    if (!(m > 0)) throw Bad();
    // The engine thickens thin lines and small text to whole pixels, so draw large and scale down.
    float big = (float)std::clamp(o.cx * 2, 1024, 2560);
    PdfPageRenderOptions opt;
    opt.DestinationWidth(std::max(1u, (UINT)(size.Width * big / m + 0.5f)));
    opt.DestinationHeight(std::max(1u, (UINT)(size.Height * big / m + 0.5f)));
    if (transparent) opt.BackgroundColor({0, 255, 255, 255});
    opt.IsIgnoringHighContrast(true);
    InMemoryRandomAccessStream png;
    page.RenderToStreamAsync(png, opt).get();
    Com<IStream> s;
    check_hresult(CreateStreamOverRandomAccessStream(winrt::get_unknown(png), IID_PPV_ARGS(s.put())));
    save(open(s.get(), GUID_ContainerFormatPng).get(), o);
}

static void svg(const BYTE* d, size_t n, const Out& o) {
    UINT w = 0, h = 0;
    BYTE* px = nullptr;
    size_t len = 0;
    if (!dcd_svg(d, n, (UINT)o.cx, &w, &h, &px, &len) || len != (size_t)w * h * 4) throw Bad();
    for (size_t i = 0; i < len; i += 4) {
        o.px[i] = px[i + 2];
        o.px[i + 1] = px[i + 1];
        o.px[i + 2] = px[i];
        o.px[i + 3] = px[i + 3];
    }
    o.size[0] = (int)w;
    o.size[1] = (int)h;
}

static void zip(const BYTE* d, size_t n, const Out& o) {
    BYTE* p = nullptr;
    size_t len = 0;
    if (!dcd_zip_preview(d, n, &p, &len)) throw Bad();
    save(open(memory(p, len).get(), GUID_ContainerFormatPng).get(), o);
}

// Blob: 32-bit length, data; repeated. Keeps the picture with the most detail.
static void previews(const BYTE* d, size_t n, const Out& o) {
    Com<IWICBitmapFrameDecode> best;
    UINT64 bestScore = 0;
    while (n > 4) {
        UINT len;
        memcpy(&len, d, 4);
        d += 4;
        n -= 4;
        try {
            auto fr = open(memory(d, len).get(), *d == 0xFF ? GUID_ContainerFormatJpeg : GUID_ContainerFormatTiff);
            UINT w, h;
            check_hresult(fr->GetSize(&w, &h));
            WICPixelFormatGUID pf;
            check_hresult(fr->GetPixelFormat(&pf));
            bool coarse = pf == GUID_WICPixelFormatBlackWhite || pf == GUID_WICPixelFormat1bppIndexed ||
                          pf == GUID_WICPixelFormat4bppIndexed;
            UINT64 score = (UINT64)std::min(std::max(w, h), (UINT)o.cx) * (coarse ? 1 : 2);
            if ((UINT64)w * h <= 100000000 && score > bestScore) {
                bestScore = score;
                best = fr;
            }
        } catch (...) {
        }
        d += len;
        n -= len;
    }
    if (!best) throw Bad();
    save(best.get(), o);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR args, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    unsigned long long in, out, size;
    wchar_t kind;
    int cx;
    if (swscanf_s(args, L"%llu %llu %llu %c %d", &in, &out, &size, &kind, 1u, &cx) != 5) return 2;
    const BYTE* d = (const BYTE*)MapViewOfFile((HANDLE)in, FILE_MAP_READ, 0, 0, 0);
    BYTE* r = (BYTE*)MapViewOfFile((HANDLE)out, FILE_MAP_WRITE, 0, 0, 0);
    if (!d || !r) return 2;
    Out o{(int*)r, r + 8, cx};
    int code = 1;
    try {
        winrt::init_apartment();
        size_t n = (size_t)size;
        if (kind == 'P' || kind == 'A')
            pdf(d, n, kind == 'A', o);
        else if (kind == 'S')
            svg(d, n, o);
        else if (kind == 'Z')
            zip(d, n, o);
        else
            previews(d, n, o);
        code = 0;
    } catch (...) {
    }
    TerminateProcess(GetCurrentProcess(), (UINT)code);  // the picture is saved; skip clean-up
    return code;
}
