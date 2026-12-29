// Photoshop .psd / .psb: the merged image scaled to the requested size, or the JPEG preview Photoshop embeds.
#include "common.h"

struct Psd {
    int ver = 1, ch = 0, w = 0, h = 0, depth = 0, mode = 0;
    BYTE pal[768];
    int clear = -1;
    bool hasPal = false, merged = true, alpha = false;
    bool photoshop = false;  // has data that Photoshop always writes, or channel names
    bool straight = false;   // the merged image is not blended onto white
    Bytes jpeg, icc;
};

static void readHeader(Reader& r, Psd& p) {
    r.skip(4);
    p.ver = (int)r.be(2);
    if (p.ver != 1 && p.ver != 2) throw Bad();
    r.skip(6);
    p.ch = (int)r.be(2);
    u64 h = r.be(4), w = r.be(4);
    if (!w || !h || w > 300000 || h > 300000 || p.ch < 1 || p.ch > 56) throw Bad();
    p.w = (int)w;
    p.h = (int)h;
    p.depth = (int)r.be(2);
    p.mode = (int)r.be(2);

    u64 n = r.be(4), end = r.pos() + n;
    if (p.mode == 2 && n >= 768) {
        r.read(p.pal, 768);
        p.hasPal = true;
    }
    r.seek(end);

    n = r.be(4);
    end = r.pos() + n;
    while (r.pos() + 12 <= end) {
        r.skip(4);
        int id = (int)r.be(2), name = (int)r.be(1);
        r.skip(name | 1);
        u64 len = r.be(4), at = r.pos();
        if (at + len > end) break;
        if (id == 1006 || id == 1045 || id == 1057) p.photoshop = true;
        if (id == 1036 && len > 28 && len < (16u << 20)) {
            r.skip(28);
            p.jpeg.resize((size_t)len - 28);
            r.read(p.jpeg.data(), p.jpeg.size());
        } else if (id == 1039 && len > 128 && len < (16u << 20)) {
            p.icc.resize((size_t)len);
            r.read(p.icc.data(), p.icc.size());
        } else if (id == 1057 && len >= 5) {
            r.skip(4);
            p.merged = r.be(1) != 0;
        } else if (id == 1047 && len >= 2)
            p.clear = (int)r.be(2);
        u64 next = at + len + (len & 1);
        if (next > end) break;
        r.seek(next);
    }
    r.seek(end);
}

// Finds out whether the merged image has transparency, then leaves the reader at the merged image.
static void readLayers(Reader& r, Psd& p) {
    int L = p.ver == 2 ? 8 : 4;
    u64 n = r.be(L), end = r.pos() + n;
    if (n > r.size() - r.pos()) throw Bad();
    if (n >= (u64)L + 2) {
        u64 info = r.be(L), at = r.pos();
        if (info >= 2) {
            int count = (short)r.be(2);
            // Some other programs mark transparency only by one more channel.
            p.straight = count > 0 && !p.photoshop && p.ch == (p.mode == 4 ? 5 : p.mode == 3 ? 4 : 2);
            p.alpha = count < 0 || p.straight;
        } else if (at + info + 4 <= end) {  // 16-bit files keep their layers in a tagged block
            r.seek(at + info);
            u64 g = r.be(4);
            if (r.pos() + g <= end) r.skip(g);
            while (r.pos() + 12 <= end) {
                UINT sig = (UINT)r.be(4), key = (UINT)r.be(4);
                if (sig != '8BIM' && sig != '8B64') break;
                bool wide = p.ver == 2 && (sig == '8B64' || key == 'Lr16' || key == 'Layr' || key == 'Mt16' ||
                                           key == 'Mtrn' || key == 'LMsk' || key == 'Alph' || key == 'FMsk' ||
                                           key == 'lnk2' || key == 'FEid' || key == 'FXid' || key == 'PxSD');
                u64 len = r.be(wide ? 8 : 4);
                if (key == 'Mt16' || key == 'Mtrn') {
                    p.alpha = true;
                    break;
                }
                if ((key == 'Lr16' || key == 'Layr') && len >= 2) {
                    p.alpha = (short)r.be(2) < 0;
                    break;
                }
                len = (len + 3) & ~3ull;
                if (len > end - r.pos()) break;
                r.skip(len);
            }
        }
    }
    r.seek(end);
}

static void unpack(const BYTE* s, size_t n, BYTE* d, size_t want) {
    size_t i = 0, x = 0;
    while (i < n && x < want) {
        int c = (signed char)s[i++];
        if (c >= 0) {
            size_t k = std::min({(size_t)c + 1, n - i, want - x});
            memcpy(d + x, s + i, k);
            i += k;
            x += k;
        } else if (c != -128) {
            if (i >= n) break;
            size_t k = std::min((size_t)(1 - c), want - x);
            memset(d + x, s[i++], k);
            x += k;
        }
    }
    if (x < want) throw Bad();
}

// How the merged image is stored and how it is reduced while reading.
struct Merged {
    int colors, use, comp, step, tw, th;
    bool bits1, indexed, alpha;
    size_t row, count;
    std::vector<UINT> lens;  // length of each compressed row
    Bytes c[5];              // one plane per channel, tw x th
};

static Merged layout(Reader& r, Psd& p, int cx) {
    Merged m;
    m.colors = p.mode == 3 ? 3 : p.mode == 4 ? 4 : (p.mode == 0 || p.mode == 1 || (p.mode == 2 && p.hasPal)) ? 1 : 0;
    m.bits1 = p.depth == 1 && p.mode == 0;
    m.indexed = p.mode == 2;
    if (!m.colors || p.ch < m.colors || !(m.bits1 || p.depth == 8 || (p.depth == 16 && !m.indexed))) throw Bad();
    readLayers(r, p);
    m.alpha = p.alpha && p.ch > m.colors && !m.indexed && !m.bits1;
    m.use = m.colors + (m.alpha ? 1 : 0);
    m.comp = (int)r.be(2);
    if (m.comp > 1) throw Bad();
    m.row = m.bits1 ? ((size_t)p.w + 7) / 8 : (size_t)p.w * (p.depth / 8);
    m.step = p.depth == 16 ? 2 : 1;
    if (m.comp == 1) {
        int L = p.ver == 2 ? 4 : 2;
        u64 rows = (u64)p.ch * p.h;
        if (rows * L > r.size() - r.pos()) throw Bad();
        m.lens.resize((size_t)rows);
        for (UINT& v : m.lens) {
            v = (UINT)r.be(L);
            if (v > m.row * 2 + 1024) throw Bad();
        }
    } else if ((u64)m.row * p.h * m.use > r.size() - r.pos())
        throw Bad();

    u64 longest = std::max({p.w, p.h, cx});  // never enlarge
    m.tw = std::max(1, (int)((u64)p.w * cx / longest));
    m.th = std::max(1, (int)((u64)p.h * cx / longest));
    m.count = (size_t)m.tw * m.th;
    for (Bytes& c : m.c) c.resize(m.count);
    return m;
}

// Reads the planes and reduces them to tw x th by exact area average.
static void readPlanes(Reader& r, const Psd& p, Merged& m) {
    ULONGLONG deadline = GetTickCount64() + 6000;  // then settle for the embedded preview
    u64 tw = m.tw, th = m.th, w = p.w, h = p.h, area = w * h;
    int fold = m.indexed ? 4 : 1;  // planes made from one stored plane
    Bytes line(m.row), packed(m.row * 2 + 1024), wide(m.bits1 || m.indexed ? p.w : 0);
    std::vector<u64> acc((size_t)tw * fold);
    size_t li = 0;
    for (int k = 0; k < m.use; k++) {
        std::fill(acc.begin(), acc.end(), 0);
        for (u64 y = 0, ty = 0; y < h; y++) {
            if (GetTickCount64() > deadline) throw Bad();
            if (m.comp == 1) {
                UINT n = m.lens[li++];
                r.read(packed.data(), n);
                unpack(packed.data(), n, line.data(), m.row);
            } else
                r.read(line.data(), m.row);
            u64 below = (y + 1) * th, edge = (ty + 1) * h;
            bool full = below >= edge;
            u64 over = full ? below - edge : 0;  // the part of this row that belongs to the next output row
            for (int q = 0; q < fold; q++) {
                const BYTE* s = line.data();
                if (m.bits1)
                    for (int x = 0; x < p.w; x++) wide[x] = (line[x >> 3] >> (7 - (x & 7)) & 1) ? 0 : 255;
                if (m.indexed)
                    for (int x = 0; x < p.w; x++) wide[x] = s[x] == p.clear ? 0 : q == 3 ? 255 : p.pal[q * 256 + s[x]];
                if (!wide.empty()) s = wide.data();
                u64* sum = &acc[(size_t)tw * q];
                for (u64 tx = 0; tx < tw; tx++) {
                    size_t i = (size_t)(tx * w / tw), j = (size_t)(((tx + 1) * w - 1) / tw);
                    UINT v = 0;
                    for (size_t x = i; x <= j; x++) v += s[x * m.step];
                    // the first and last pixel can lie partly outside
                    u64 a = v * tw - s[i * m.step] * (tx * w - i * tw) - s[j * m.step] * ((j + 1) * tw - (tx + 1) * w);
                    sum[tx] += a * (th - over);
                    if (full) {
                        m.c[k + q][(size_t)(ty * tw + tx)] = (BYTE)((sum[tx] + area / 2) / area);
                        sum[tx] = a * over;
                    }
                }
            }
            ty += full;
        }
    }
}

static HBITMAP fromMerged(Reader& r, Psd& p, int cx) {
    Merged m = layout(r, p, cx);
    readPlanes(r, p, m);
    Bytes* c = m.c;
    Bytes a;
    if (m.alpha) a = c[m.colors];  // a copy: gray files need that plane again for a colour
    if (m.indexed) a = c[3];
    // Photoshop blends the merged image onto white. Undo that before converting colours.
    if (m.alpha && !p.straight)
        for (size_t i = 0; i < m.count; i++)
            for (int q = 0; q < m.colors; q++) {
                int A = a[i];
                c[q][i] = A ? (BYTE)std::min(255, std::max(0, ((c[q][i] - (255 - A)) * 255 + A / 2) / A)) : 0;
            }
    bool converted =
        !m.indexed && !m.bits1 && (toSrgb(p.icc, m.colors, c, m.count) || (p.mode == 4 && toSrgb({}, 4, c, m.count)));
    if (!converted && m.colors == 1 && !m.indexed) {
        c[1] = c[0];
        c[2] = c[0];
    }

    Bytes px(m.count * 4);
    BYTE* d = px.data();
    for (size_t i = 0; i < m.count; i++, d += 4) {
        int A = a.empty() ? 255 : a[i];
        for (int q = 0; q < 3; q++)
            d[2 - q] = (BYTE)(m.indexed ? c[q][i] : (c[q][i] * A + 127) / 255);  // indexed: already premultiplied
        d[3] = (BYTE)A;
    }
    keepVisible(px.data(), m.tw, m.th, 80, 80);
    BYTE* bits;
    HBITMAP b = makeBitmap(m.tw, m.th, &bits);
    memcpy(bits, px.data(), px.size());
    return b;
}

HBITMAP psdThumbnail(Reader& r, int cx) {
    Psd p;
    readHeader(r, p);
    if (p.merged) {
        try {
            return fromMerged(r, p, cx);
        } catch (const Bad&) {
        }
    }
    if (p.jpeg.empty()) throw Bad();
    return previewThumbnail({p.jpeg}, cx);
}
