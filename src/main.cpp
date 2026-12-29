// DCD Thumbs: Explorer thumbnails for design files. No network, no file writes, no settings.
#include "common.h"
#include <thumbcache.h>
#include <wrl/module.h>
#pragma comment(lib, "ole32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "runtimeobject")
#pragma comment(lib, "shlwapi")

using namespace Microsoft::WRL;

static HBITMAP thumbnail(IStream* st, int cx) {
    Reader r(st);
    u64 magic = r.be(4);
    r.seek(0);
    return magic == 0x38425053 ? psdThumbnail(r, cx) : documentThumbnail(r, cx);
}

class __declspec(uuid("7C0E6B52-3D0B-4E0C-9A5E-6B1F2D8C41A7")) Provider
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IInitializeWithStream, IThumbnailProvider> {
    ComPtr<IStream> s;

public:
    IFACEMETHODIMP Initialize(IStream* st, DWORD) {
        if (s) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!st) return E_POINTER;
        s = st;
        return S_OK;
    }
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* b, WTS_ALPHATYPE* a) {
        if (!b || !a) return E_POINTER;
        *b = nullptr;
        *a = WTSAT_UNKNOWN;
        if (!s) return E_UNEXPECTED;
        try {
            *b = thumbnail(s.Get(), (int)std::clamp(cx, 1u, 2560u));
            *a = WTSAT_ARGB;
            return S_OK;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }
};

CoCreatableClass(Provider);

STDAPI DllGetClassObject(REFCLSID c, REFIID i, void** o) { return Module<InProc>::GetModule().GetClassObject(c, i, o); }
STDAPI DllCanUnloadNow() { return Module<InProc>::GetModule().GetObjectCount() == 0 ? S_OK : S_FALSE; }
