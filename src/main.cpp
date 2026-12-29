// DCD Thumbs: Explorer thumbnails for design files. No network, no file writes, no settings.
#include "common.h"
#include <thumbcache.h>
#pragma comment(lib, "ole32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "shlwapi")

// {7C0E6B52-3D0B-4E0C-9A5E-6B1F2D8C41A7}
static const CLSID CLSID_DcdThumbs = {0x7c0e6b52, 0x3d0b, 0x4e0c, {0x9a, 0x5e, 0x6b, 0x1f, 0x2d, 0x8c, 0x41, 0xa7}};
static long g_refs = 0;

static HBITMAP thumbnail(IStream* st, int cx) {
    Reader r(st);
    u64 magic = r.be(4);
    r.seek(0);
    return magic == 0x38425053 ? psdThumbnail(r, cx) : documentThumbnail(r, cx);
}

class Provider : public IInitializeWithStream, public IThumbnailProvider {
    long refs = 1;
    IStream* s = nullptr;
    ~Provider() {
        if (s) s->Release();
        InterlockedDecrement(&g_refs);
    }

public:
    Provider() { InterlockedIncrement(&g_refs); }
    IFACEMETHODIMP QueryInterface(REFIID i, void** o) {
        if (!o) return E_POINTER;
        if (i == IID_IUnknown || i == __uuidof(IInitializeWithStream))
            *o = static_cast<IInitializeWithStream*>(this);
        else if (i == __uuidof(IThumbnailProvider))
            *o = static_cast<IThumbnailProvider*>(this);
        else {
            *o = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&refs); }
    IFACEMETHODIMP_(ULONG) Release() {
        long n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }
    IFACEMETHODIMP Initialize(IStream* st, DWORD) {
        if (s) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!st) return E_POINTER;
        return st->QueryInterface(IID_PPV_ARGS(&s));
    }
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* b, WTS_ALPHATYPE* a) {
        if (!b || !a) return E_POINTER;
        *b = nullptr;
        *a = WTSAT_UNKNOWN;
        if (!s) return E_UNEXPECTED;
        try {
            *b = thumbnail(s, (int)std::min(std::max(cx, 1u), 2560u));
            *a = WTSAT_ARGB;
            return S_OK;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }
};

class Factory : public IClassFactory {
    long refs = 1;

public:
    Factory() { InterlockedIncrement(&g_refs); }
    virtual ~Factory() { InterlockedDecrement(&g_refs); }
    IFACEMETHODIMP QueryInterface(REFIID i, void** o) {
        if (!o) return E_POINTER;
        if (i != IID_IUnknown && i != IID_IClassFactory) {
            *o = nullptr;
            return E_NOINTERFACE;
        }
        *o = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&refs); }
    IFACEMETHODIMP_(ULONG) Release() {
        long n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID i, void** o) {
        if (outer) return CLASS_E_NOAGGREGATION;
        Provider* p = new (std::nothrow) Provider();
        if (!p) return E_OUTOFMEMORY;
        HRESULT h = p->QueryInterface(i, o);
        p->Release();
        return h;
    }
    IFACEMETHODIMP LockServer(BOOL l) {
        l ? InterlockedIncrement(&g_refs) : InterlockedDecrement(&g_refs);
        return S_OK;
    }
};

STDAPI DllGetClassObject(REFCLSID c, REFIID i, void** o) {
    if (c != CLSID_DcdThumbs) return CLASS_E_CLASSNOTAVAILABLE;
    Factory* f = new (std::nothrow) Factory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT h = f->QueryInterface(i, o);
    f->Release();
    return h;
}
STDAPI DllCanUnloadNow() { return g_refs ? S_FALSE : S_OK; }
