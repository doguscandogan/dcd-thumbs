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

HBITMAP previewThumbnail(const std::vector<Bytes>& previews, int cx) {
    u64 size = 0;
    for (auto& p : previews) size += 4 + p.size();
    return inWorker(
        'I', size,
        [&](BYTE* d) {
            for (auto& p : previews) {
                UINT n = (UINT)p.size();
                memcpy(d, &n, 4);
                memcpy(d + 4, p.data(), n);
                d += 4 + n;
            }
        },
        cx);
}

// Adobe apps store base64 JPEGs in the XMP metadata, which is plain text inside the file.
static void findXmp(Reader& r, std::vector<Bytes>& found, bool inBlocks = false) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char tag[] = "GImg:image";  // xmpGImg, or xapGImg before 2006 or so; an element or an attribute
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
            auto x = (const char*)memchr(digits, c, 64);
            if (!x) continue;
            v = v << 6 | (UINT)(x - digits);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                img.push_back((BYTE)(v >> bits));
            }
        }
        at = r.pos();
        if (img.size() > 100 && img[0] == 0xFF && img[1] == 0xD8) found.push_back(std::move(img));
    }
}

// EPS with a binary header carries a TIFF preview.
static void findTiff(Reader& r, std::vector<Bytes>& found) {
    UINT h[7];
    r.seek(0);
    r.read((BYTE*)h, sizeof h);
    UINT at = h[5], len = h[6];
    if (!len || len > (64u << 20) || (u64)at + len > r.size()) return;
    Bytes p(len);
    r.seek(at);
    r.read(p.data(), len);
    found.push_back(std::move(p));
}

// The first preview in the metadata is the file's own. Others can belong to pictures placed in it.
static HBITMAP ownPreview(Reader& r, int cx) {
    std::vector<Bytes> found;
    findXmp(r, found);
    if (!found.empty()) found.resize(1);
    return previewThumbnail(found, cx);
}

// illustrator: made by Illustrator. noticeOnly: saved without PDF content, so the page is only Illustrator's notice.
static HBITMAP pdfThumbnail(Reader& r, bool illustrator, bool noticeOnly, int cx) {
    const u64 limit = 400u << 20;
    if (noticeOnly) {
        try {
            return ownPreview(r, cx);
        } catch (const Bad&) {
        }
    }
    HBITMAP b;
    try {
        b = wholeFile(r, 'P', limit, cx);
    } catch (const Bad&) {
        if (!illustrator) throw;
        return ownPreview(r, cx);
    }
    // White artwork cannot be seen on the white page. If the page looks empty, draw it without the paper.
    BITMAP m = {};
    GetObject(b, sizeof m, &m);
    if (shades((const BYTE*)m.bmBits, (size_t)m.bmWidth * m.bmHeight).light < 100) return b;
    try {
        HBITMAP t = wholeFile(r, 'A', limit, cx);
        GetObject(t, sizeof m, &m);
        Shades s = shades((const BYTE*)m.bmBits, (size_t)m.bmWidth * m.bmHeight);
        if (s.clear >= 2 && s.light > 60) {
            paintBehind((BYTE*)m.bmBits, m.bmWidth, m.bmHeight, Backdrop::Checker);
            std::swap(b, t);
        }
        DeleteObject(t);
    } catch (...) {  // keep the picture that is ready
    }
    return b;
}

HBITMAP documentThumbnail(Reader& r, int cx) {
    static const BYTE indd[8] = {0x06, 0x06, 0xED, 0xF5, 0xD8, 0x1D, 0x46, 0xE5};
    BYTE h[64 << 10] = {};
    size_t n = (size_t)std::min<u64>(sizeof h, r.size());
    r.read(h, n);
    auto starts = [&](const void* m, size_t k) { return n >= k && !memcmp(h, m, k); };
    auto has = [&](const char* m, size_t within) {
        size_t e = std::min(n, within);
        return std::search(h, h + e, m, m + strlen(m)) != h + e;
    };
    std::vector<Bytes> found;
    if (starts("PK\3\4", 4)) return wholeFile(r, 'Z', 400u << 20, cx);
    bool dos = starts("\xC5\xD0\xD3\xC6", 4);
    if (dos || starts(indd, 8) || has("%!PS", 16)) {
        if (dos) findTiff(r, found);
        findXmp(r, found, starts(indd, 8));
        return previewThumbnail(found, cx);
    }
    if (has("%PDF-", 1028) && !has("<svg", 1024)) {
        // The file's own metadata is near the start. Placed pictures have some too.
        bool notice = has("<x:xmpmeta", 4096) && has("<dc:format>application/vnd.adobe.illustrator", n) &&
                      !has("<dc:format>application/pdf", n);
        return pdfThumbnail(r, has("Adobe Illustrator", 4096), notice, cx);
    }
    return wholeFile(r, 'S', 32u << 20, cx);
}
