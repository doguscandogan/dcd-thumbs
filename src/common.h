// Shared by all formats.
#pragma once
#define NOMINMAX
#include <windows.h>
#include <shlwapi.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <new>
#include <vector>

typedef unsigned long long u64;
typedef std::vector<BYTE> Bytes;
struct Bad {};  // malformed or unsupported file

class Reader {
    IStream* s;
    std::vector<BYTE> buf;
    u64 base = 0;
    size_t have = 0, at = 0;
    u64 total = 0;

public:
    explicit Reader(IStream* st) : s(st), buf(1 << 18) {
        STATSTG t = {};
        if (FAILED(s->Stat(&t, STATFLAG_NONAME))) throw Bad();
        total = t.cbSize.QuadPart;
        seek(0);
    }
    u64 pos() const { return base + at; }
    u64 size() const { return total; }
    void seek(u64 p) {
        if (p > total) throw Bad();
        if (have && p >= base && p <= base + have) {
            at = (size_t)(p - base);
            return;
        }
        LARGE_INTEGER l;
        l.QuadPart = (LONGLONG)p;
        if (FAILED(s->Seek(l, STREAM_SEEK_SET, nullptr))) throw Bad();
        base = p;
        have = at = 0;
    }
    void skip(u64 n) {
        if (n > total - pos()) throw Bad();
        seek(pos() + n);
    }
    void read(BYTE* d, size_t n) {
        while (n) {
            if (at == have) {
                base += have;
                have = at = 0;
                ULONG got = 0;
                if (FAILED(s->Read(buf.data(), (ULONG)buf.size(), &got)) || !got) throw Bad();
                have = got;
            }
            size_t k = std::min(n, have - at);
            memcpy(d, buf.data() + at, k);
            d += k;
            n -= k;
            at += k;
        }
    }
    u64 be(int n) {
        BYTE b[8];
        read(b, n);
        u64 v = 0;
        for (int i = 0; i < n; i++) v = v << 8 | b[i];
        return v;
    }
};

// One stored preview image. The worker decodes all candidates and keeps the most detailed one.
struct Preview {
    char format;
    Bytes data;
};  // 'J' JPEG, 'T' TIFF

// image.cpp
void fit(int w, int h, int cx, int& tw, int& th);  // shrink to cx, never enlarge
HBITMAP makeBitmap(int w, int h, BYTE** bits);     // 32-bit top-down, premultiplied BGRA
HBITMAP shrink(const Bytes& bgra, int w, int h, int tw, int th);
struct Shades {
    int dark = 0, light = 0, clear = 0;
    bool empty = true;
};  // percent of the visible part; clear: percent of all pixels
Shades shades(const BYTE* bgra, size_t count);
enum class Backdrop { White, Checker };
void paintBehind(BYTE* bgra, int w, int h, Backdrop kind);
// Dark artwork on a transparent background disappears in Explorer's dark theme and white artwork in the light one.
// Paints white or a checkerboard behind it if more than these percentages of it are that dark or light.
void keepVisible(BYTE* bgra, int w, int h, int darkPercent, int lightPercent);

// colour.cpp
bool toSrgb(const Bytes& icc, int channels, Bytes* planes, size_t count);  // fills planes 0 to 2

// launch.cpp
HBITMAP inWorker(char kind, u64 size, const std::function<void(BYTE*)>& fill, int cx);

// documents.cpp: PDF, AI, EPS, INDD, SVG, Sketch, KRA, ORA
HBITMAP previewThumbnail(const std::vector<Preview>& previews, int cx);
HBITMAP documentThumbnail(Reader& r, int cx);

// psd.cpp
HBITMAP psdThumbnail(Reader& r, int cx);
