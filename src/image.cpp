// Bitmaps: size, scaling, and the background behind transparent artwork.
#include "common.h"

void fit(int w, int h, int cx, int& tw, int& th) {
    int m = std::max(w, h);
    if (m <= cx) {
        tw = w;
        th = h;
        return;
    }
    tw = std::max(1, (int)((long long)w * cx / m));
    th = std::max(1, (int)((long long)h * cx / m));
}

HBITMAP makeBitmap(int w, int h, BYTE** bits) {
    BITMAPINFO b = {};
    b.bmiHeader.biSize = sizeof(b.bmiHeader);
    b.bmiHeader.biWidth = w;
    b.bmiHeader.biHeight = -h;
    b.bmiHeader.biPlanes = 1;
    b.bmiHeader.biBitCount = 32;
    HBITMAP r = CreateDIBSection(nullptr, &b, DIB_RGB_COLORS, (void**)bits, nullptr, 0);
    if (!r) throw std::bad_alloc();
    return r;
}

// Exact area average, for the last step down to the requested size.
HBITMAP shrink(const Bytes& s, int w, int h, int tw, int th) {
    BYTE* d;
    HBITMAP bmp = makeBitmap(tw, th, &d);
    if (w == tw && h == th) {
        memcpy(d, s.data(), s.size());
        return bmp;
    }
    std::vector<float> sum((size_t)tw * 4);
    double sx = (double)w / tw, sy = (double)h / th;
    for (int ty = 0; ty < th; ty++) {
        double y0 = ty * sy, y1 = std::min((double)h, y0 + sy);
        std::fill(sum.begin(), sum.end(), 0.f);
        for (int y = (int)y0; y < h && y < y1; y++) {
            float wy = (float)(std::min(y1, y + 1.0) - std::max(y0, (double)y));
            const BYTE* line = s.data() + (size_t)y * w * 4;
            for (int tx = 0; tx < tw; tx++) {
                double x0 = tx * sx, x1 = std::min((double)w, x0 + sx);
                for (int x = (int)x0; x < w && x < x1; x++) {
                    float k = wy * (float)(std::min(x1, x + 1.0) - std::max(x0, (double)x));
                    for (int q = 0; q < 4; q++) sum[(size_t)tx * 4 + q] += k * line[(size_t)x * 4 + q];
                }
            }
        }
        float area = (float)(sx * sy);
        for (int i = 0; i < tw * 4; i++) *d++ = (BYTE)std::min(255.f, sum[i] / area + 0.5f);
    }
    return bmp;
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
    if (count) s.clear = (int)(clear * 100 / count);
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
    if (s.clear < 2 || s.empty) return;
    if (s.dark > darkPercent && s.dark >= s.light)
        paintBehind(bgra, w, h, Backdrop::White);
    else if (s.light > lightPercent)
        paintBehind(bgra, w, h, Backdrop::Checker);
}
