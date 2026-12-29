// test.exe <outdir> <seconds of fuzzing> <files...>   Drives the provider directly, without registering it.
#include "src/main.cpp"
#include <wincodec.h>
#include <cstdio>
#include <string>
#include <cstdlib>
// Every allocation ends right before an inaccessible page and is unmapped when freed, so overruns and use-after-free
// crash at once.
void* operator new(size_t n) {
    n = (n + 7) & ~(size_t)7;
    size_t body = (n + 4095) & ~(size_t)4095;
    if (!body) body = 4096;
    BYTE* b = (BYTE*)VirtualAlloc(nullptr, body + 4096, MEM_RESERVE, PAGE_NOACCESS);
    if (!b || !VirtualAlloc(b, body, MEM_COMMIT, PAGE_READWRITE)) throw std::bad_alloc();
    return b + body - n;
}
void* operator new(size_t n, const std::nothrow_t&) noexcept {
    try {
        return operator new(n);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* p) noexcept {
    MEMORY_BASIC_INFORMATION m;
    if (p && VirtualQuery(p, &m, sizeof m)) VirtualFree(m.AllocationBase, 0, MEM_RELEASE);
}
void operator delete(void* p, size_t) noexcept { operator delete(p); }
template <class T>
struct Com {
    T* p = nullptr;
    ~Com() {
        if (p) p->Release();
    }
    T* operator->() { return p; }
    T** operator&() { return &p; }
};
static HRESULT run(IStream* s, UINT cx, HBITMAP* b) {
    IClassFactory* f;
    IInitializeWithStream* i;
    IThumbnailProvider* t;
    WTS_ALPHATYPE a;
    DllGetClassObject(CLSID_DcdThumbs, IID_PPV_ARGS(&f));
    f->CreateInstance(nullptr, IID_PPV_ARGS(&i));
    f->Release();
    i->Initialize(s, 0);
    i->QueryInterface(IID_PPV_ARGS(&t));
    HRESULT h = t->GetThumbnail(cx, b, &a);
    t->Release();
    i->Release();
    return h;
}
static void png(HBITMAP b, const std::wstring& path) {
    Com<IWICImagingFactory> f;
    Com<IWICStream> s;
    Com<IWICBitmapEncoder> e;
    Com<IWICBitmapFrameEncode> fr;
    Com<IWICBitmap> w;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    f->CreateBitmapFromHBITMAP(b, nullptr, WICBitmapUsePremultipliedAlpha, &w);
    f->CreateStream(&s);
    s->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e);
    e->Initialize(s.p, WICBitmapEncoderNoCache);
    e->CreateNewFrame(&fr, nullptr);
    fr->Initialize(nullptr);
    fr->WriteSource(w.p, nullptr);
    fr->Commit();
    e->Commit();
}
int wmain(int n, wchar_t** v) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int bad = 0;
    ULONGLONG budget = _wtoi(v[2]) * 1000ull;
    std::vector<std::vector<BYTE>> seeds;
    for (int k = 3; k < n; k++)
        for (UINT cx : {256u, 1024u}) {
            IStream* s = nullptr;
            if (FAILED(SHCreateStreamOnFileEx(v[k], STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &s))) {
                printf("OPENFAIL %ls\n", v[k]);
                bad++;
                continue;
            }
            STATSTG z;
            s->Stat(&z, STATFLAG_NONAME);
            ULONGLONG t0 = GetTickCount64();
            HBITMAP b = nullptr;
            HRESULT h = run(s, cx, &b);
            BITMAP m = {};
            if (b) GetObject(b, sizeof m, &m);
            printf("%08X %4u -> %ldx%ld %5llu ms  %ls\n", h, cx, m.bmWidth, m.bmHeight, GetTickCount64() - t0,
                   PathFindFileNameW(v[k]));
            if (h) bad++;
            if (b) {
                png(b, std::wstring(v[1]) + L"\\" + std::to_wstring(k - 2) + (cx == 256 ? L".png" : L"-1024.png"));
                DeleteObject(b);
            }
            if (cx == 256 && z.cbSize.QuadPart && z.cbSize.QuadPart < 400000) {
                std::vector<BYTE> d((size_t)z.cbSize.QuadPart);
                ULONG g;
                LARGE_INTEGER o = {};
                s->Seek(o, 0, 0);
                s->Read(d.data(), (ULONG)d.size(), &g);
                seeds.push_back(d);
            }
            s->Release();
        }
    ULONGLONG end = GetTickCount64() + budget;
    UINT rounds = 0, ok = 0, x = 12345;
    auto rnd = [&] {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    };
    while (!seeds.empty() && GetTickCount64() < end) {
        auto d = seeds[rnd() % seeds.size()];
        int m = 1 + rnd() % 12;
        size_t range = rnd() % 2 ? std::min<size_t>(d.size(), 40) : d.size();
        while (m--) d[rnd() % range] = (BYTE)rnd();
        if (rnd() % 4 == 0) d.resize(rnd() % d.size() + 1);
        IStream* s = SHCreateMemStream(d.data(), (UINT)d.size());
        HBITMAP b = nullptr;
        if (run(s, 96, &b) == S_OK) ok++;
        if (b) DeleteObject(b);
        s->Release();
        rounds++;
    }
    printf("fuzz: %u rounds, %u still decoded, no crash; live objects %ld; failures %d\n", rounds, ok, g_refs, bad);
    return bad;
}
