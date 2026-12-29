// Bitmaps: size, scaling, and the background behind transparent artwork.
#include "common.h"

void fit(int w, int h, int cx, int& tw, int& th) {
    int m = std::max({w, h, cx});
    tw = std::max(1, (int)((long long)w * cx / m));
    th = std::max(1, (int)((long long)h * cx / m));
}

HBITMAP makeBitmap(int w, int h, BYTE** bits) {
    BITMAPINFO b = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32}};
    HBITMAP r = CreateDIBSection(nullptr, &b, DIB_RGB_COLORS, (void**)bits, nullptr, 0);
    if (!r) throw std::bad_alloc();
    return r;
}

Shades shades(const BYTE* bgra, size_t count) {
    Shades s;
    u64 seen = 0, dark = 0, light = 0, clear = 0;
    for (size_t i = 0; i < count; i++) {
        const BYTE* p = bgra + i * 4;
        int a = p[3];
        if (a < 250) clear++;
        if (a < 32) continue;
        int lum = (p[0] * 29 + p[1] * 150 + p[2] * 77) / a;  // unpremultiplied, 0..256
        seen += a;
        if (lum < 70)
            dark += a;
        else if (lum > 215)
            light += a;
    }
    s.empty = !seen;
    if (seen) {
        s.dark = (int)(dark * 100 / seen);
        s.light = (int)(light * 100 / seen);
    }
    s.clear = (int)(clear * 100 / count);
    return s;
}

void paintBehind(BYTE* bgra, int w, int h, Backdrop kind) {
    int square = std::max(2, std::max(w, h) / 32);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            BYTE* p = bgra + ((size_t)y * w + x) * 4;
            int paper = kind == Backdrop::White ? 255 : (x / square + y / square) % 2 ? 92 : 116;
            int add = paper * (255 - p[3]) / 255;
            for (int q = 0; q < 3; q++) p[q] = (BYTE)std::min(255, p[q] + add);
            p[3] = 255;
        }
}

void keepVisible(BYTE* bgra, int w, int h, int darkPercent, int lightPercent) {
    Shades s = shades(bgra, (size_t)w * h);
    if (s.empty) throw Empty();
    if (s.clear < 2) return;
    if (s.dark > darkPercent && s.dark >= s.light)
        paintBehind(bgra, w, h, Backdrop::White);
    else if (s.light > lightPercent)
        paintBehind(bgra, w, h, Backdrop::Checker);
}
