// Colour profiles, through the colour management built into Windows.
#include "common.h"
#include <icm.h>
#include <cmath>
#pragma comment(lib, "mscms")

struct Profile {
    HPROFILE h;
    ~Profile() {
        if (h) CloseColorProfile(h);
    }
};
struct Transform {
    HTRANSFORM h;
    ~Transform() {
        if (h) DeleteColorTransform(h);
    }
};

// Converts gray, RGB or CMYK planes (CMYK: 255 = no ink) to sRGB with the file's own profile. False if Windows cannot
// use it.
bool toSrgb(const Bytes& icc, int channels, Bytes* c, size_t count) {
    if (icc.empty() && channels != 4) return false;
    wchar_t srgb[] = L"sRGB Color Space Profile.icm", swop[] = L"RSWOP.icm";  // both come with Windows
    PROFILE a = {PROFILE_MEMBUFFER, (void*)icc.data(), (DWORD)icc.size()};
    if (icc.empty()) a = {PROFILE_FILENAME, swop, sizeof swop};
    PROFILE b = {PROFILE_FILENAME, srgb, sizeof srgb};
    Profile from{OpenColorProfileW(&a, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING)},
        to{OpenColorProfileW(&b, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING)};
    if (!from.h || !to.h) return false;
    PROFILEHEADER ph;
    if (!GetColorProfileHeader(from.h, &ph) || ph.phDataColorSpace != (DWORD)(channels == 1   ? SPACE_GRAY
                                                                              : channels == 3 ? SPACE_RGB
                                                                                              : SPACE_CMYK))
        return false;
    HPROFILE ps[2] = {from.h, to.h};
    DWORD intent[2] = {INTENT_RELATIVE_COLORIMETRIC, INTENT_RELATIVE_COLORIMETRIC};
    Transform t{CreateMultiProfileTransform(ps, 2, intent, 2, BEST_MODE, INDEX_DONT_CARE)};
    if (!t.h) return false;
    COLORTYPE type = channels == 1 ? COLOR_GRAY : channels == 3 ? COLOR_RGB : COLOR_CMYK;

    // Photoshop maps the darkest ink to black (black point compensation). Windows does not, so do it here, in linear
    // light.
    auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); };
    auto enc = [](double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055; };
    BYTE curve[4096];
    double black = 0;
    if (channels == 4) {
        COLOR k = {}, x = {};
        k.cmyk.cyan = k.cmyk.magenta = k.cmyk.yellow = k.cmyk.black = 65535;
        HPROFILE back[2] = {to.h, from.h};
        DWORD perceptual[2] = {INTENT_PERCEPTUAL, INTENT_PERCEPTUAL};
        Transform ink{CreateMultiProfileTransform(back, 2, perceptual, 2, BEST_MODE, INDEX_DONT_CARE)};
        if (ink.h) TranslateColors(ink.h, &x, 1, COLOR_RGB, &k, type);  // the mix this profile uses for black
        if (!TranslateColors(t.h, &k, 1, type, &x, COLOR_RGB)) return false;
        black = std::min(0.18, 0.2126 * lin(x.rgb.red / 65535.0) + 0.7152 * lin(x.rgb.green / 65535.0) +
                                   0.0722 * lin(x.rgb.blue / 65535.0));
    }
    for (int i = 0; i < 4096; i++)
        curve[i] =
            (BYTE)(255 * std::min(1.0, std::max(0.0, enc(std::max(0.0, (lin(i / 4095.0) - black) / (1 - black))))) +
                   0.5);

    std::vector<COLOR> px(65536);
    for (size_t at = 0; at < count; at += px.size()) {
        size_t m = std::min(px.size(), count - at);
        for (size_t i = 0; i < m; i++)
            for (int q = 0; q < channels; q++) {
                int v = c[q][at + i];
                ((WORD*)&px[i])[q] =
                    (WORD)((channels == 4 ? 255 - v : v) * 257);  // the members of COLOR are consecutive WORDs
            }
        std::vector<COLOR> res(m);
        if (!TranslateColors(t.h, px.data(), (DWORD)m, type, res.data(), COLOR_RGB)) return false;
        for (size_t i = 0; i < m; i++) {
            c[0][at + i] = curve[res[i].rgb.red >> 4];
            c[1][at + i] = curve[res[i].rgb.green >> 4];
            c[2][at + i] = curve[res[i].rgb.blue >> 4];
        }
    }
    return true;
}
