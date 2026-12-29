// Everything that is not a PSD: finds what to draw and hands it to the worker.
#include "common.h"

static HBITMAP wholeFile(Reader& r, char kind, u64 limit, int cx) {
    if (r.size() > limit) throw Bad();
    return inWorker(
        kind, r.size(),
        [&](BYTE* d) {
            r.seek(0);
            r.read(d, (size_t)r.size());
        },
        cx);
}

HBITMAP previewThumbnail(const std::vector<Preview>& previews, int cx) {
    u64 size = 0;
    for (auto& p : previews) size += 5 + p.data.size();
    return inWorker(
        'I', size,
        [&](BYTE* d) {
            for (auto& p : previews) {
                UINT n = (UINT)p.data.size();
                *d++ = (BYTE)p.format;
                memcpy(d, &n, 4);
                memcpy(d + 4, p.data.data(), n);
                d += 4 + n;
            }
        },
        cx);
}

// Adobe apps store base64 JPEGs in the XMP metadata, which is plain text inside the file.
static void findXmp(Reader& r, std::vector<Preview>& found, bool inBlocks = false) {
    static const char tag[] = "GImg:image>";  // xmpGImg, or xapGImg before 2006 or so
    const size_t T = sizeof(tag) - 1, CHUNK = 1 << 20;
    Bytes buf;
    u64 end = std::min(r.size(), (u64)512 << 20), at = 0;
    for (int tries = 0; at < end && tries < 16;) {
        size_t n = (size_t)std::min<u64>(CHUNK, end - at);
        buf.resize(n);
        r.seek(at);
        r.read(buf.data(), n);
        auto hit = std::search(buf.begin(), buf.end(), tag, tag + T);
        if (hit == buf.end()) {
            if (n <= T) break;
            at += at + n < end ? n - T : n;
            continue;
        }
        tries++;
        r.seek(at + (hit - buf.begin()) + T);
        Bytes img;
        UINT v = 0;
        int bits = 0;
        bool entity = false;
        for (u64 stop = std::min<u64>(end, r.pos() + (4u << 20)); r.pos() < stop;) {
            BYTE c = (BYTE)r.be(1);
            int x;
            if (c == '<') break;
            if (!c && inBlocks) {  // InDesign ends each 4 KB block with data of its own
                r.seek(std::min(end, (r.pos() + 4095) & ~4095ull));
                continue;
            }
            if (c == '&') {
                entity = true;
                continue;
            }  // line breaks are written as &#xA;
            if (entity) {
                if (c == ';') entity = false;
                continue;
            }
            if (c >= 'A' && c <= 'Z')
                x = c - 'A';
            else if (c >= 'a' && c <= 'z')
                x = c - 'a' + 26;
            else if (c >= '0' && c <= '9')
                x = c - '0' + 52;
            else if (c == '+')
                x = 62;
            else if (c == '/')
                x = 63;
            else
                continue;
            v = v << 6 | (UINT)x;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                img.push_back((BYTE)(v >> bits));
            }
        }
        at = r.pos();
        if (img.size() > 100 && img[0] == 0xFF && img[1] == 0xD8) found.push_back({'J', std::move(img)});
    }
}

// EPS with a binary header carries a TIFF preview.
static void findTiff(Reader& r, std::vector<Preview>& found) {
    BYTE h[28];
    r.seek(0);
    r.read(h, sizeof h);
    auto le = [&](int o) { return (UINT)h[o] | (UINT)h[o + 1] << 8 | (UINT)h[o + 2] << 16 | (UINT)h[o + 3] << 24; };
    UINT at = le(20), len = le(24);
    if (!at || len <= 8 || len > (64u << 20) || (u64)at + len > r.size()) return;
    Preview p{'T', Bytes(len)};
    r.seek(at);
    r.read(p.data.data(), len);
    found.push_back(std::move(p));
}

static HBITMAP pdfOrPreview(Reader& r, int cx) {
    try {
        return wholeFile(r, 'P', 400u << 20, cx);
    } catch (const Bad&) {
    }
    std::vector<Preview> found;
    findXmp(r, found);
    return previewThumbnail(found, cx);
}

static HBITMAP illustrator(Reader& r, int cx) {
    HBITMAP b = nullptr;
    // Illustrator's own preview is exact at the size it was made for. Its PDF part can show seams, or only a notice.
    if (cx <= 256) {
        std::vector<Preview> found;
        findXmp(r, found);
        if (!found.empty()) {
            found.resize(1);
            try {
                b = previewThumbnail(found, cx);
            } catch (const Bad&) {
            }
        }
    }
    if (!b) b = pdfOrPreview(r, cx);
    // Both are on white paper, where white artwork cannot be seen. If so, draw it without the paper.
    BITMAP m = {};
    GetObject(b, sizeof m, &m);
    if (shades((const BYTE*)m.bmBits, (size_t)m.bmWidth * m.bmHeight).light < 40) return b;
    try {
        HBITMAP t = wholeFile(r, 'A', 400u << 20, cx);
        GetObject(t, sizeof m, &m);
        Shades s = shades((const BYTE*)m.bmBits, (size_t)m.bmWidth * m.bmHeight);
        if (s.clear >= 2 && s.light > 60) {
            paintBehind((BYTE*)m.bmBits, m.bmWidth, m.bmHeight, Backdrop::Checker);
            std::swap(b, t);
        }
        DeleteObject(t);
    } catch (const Bad&) {
    }
    return b;
}

HBITMAP documentThumbnail(Reader& r, int cx) {
    static const BYTE indd[8] = {0x06, 0x06, 0xED, 0xF5, 0xD8, 0x1D, 0x46, 0xE5};
    BYTE h[4096] = {};
    size_t n = (size_t)std::min<u64>(sizeof h, r.size());
    r.read(h, n);
    auto starts = [&](const void* m, size_t k) { return n >= k && !memcmp(h, m, k); };
    auto has = [&](const char* m, size_t within) {
        size_t e = std::min(n, within);
        return std::search(h, h + e, m, m + strlen(m)) != h + e;
    };
    std::vector<Preview> found;
    if (starts("PK\3\4", 4)) return wholeFile(r, 'Z', 400u << 20, cx);
    bool dos = starts("\xC5\xD0\xD3\xC6", 4) && n >= 28;
    if (dos || starts(indd, 8) || has("%!PS", 16)) {
        if (dos) findTiff(r, found);
        findXmp(r, found, starts(indd, 8));
        return previewThumbnail(found, cx);
    }
    if (has("%PDF-", 1024) && !has("<svg", 1024)) {
        if (has("Adobe Illustrator", sizeof h)) return illustrator(r, cx);
        return pdfOrPreview(r, cx);
    }
    return wholeFile(r, 'S', 32u << 20, cx);
}
