#include "speaker_card.h"
#include "platform.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <vector>

CardLayout card_layout(int w, int h)
{
    CardLayout L;
    L.radius = std::max(4, static_cast<int>(std::lround(h * 0.20)));
    L.cx = w / 2;
    L.cy = static_cast<int>(std::lround(h * 0.42));
    L.name_px = std::max(8, static_cast<int>(std::lround(h * 0.058)));
    L.name_top = L.cy + L.radius + static_cast<int>(std::lround(h * 0.045));
    L.name_max_w = std::max(16, static_cast<int>(w * 0.8));
    L.initials_px = std::max(8, static_cast<int>(std::lround(L.radius * 0.85)));
    return L;
}

namespace {
inline uint8_t mix(uint8_t a, uint8_t b, double t)   // a -> b by t (0..1)
{
    return static_cast<uint8_t>(std::lround(a + (b - a) * t));
}

// Average n x n blocks (used before big downscales so bilinear doesn't alias).
BgraImage box_shrink(const BgraImage &src, int n)
{
    BgraImage out;
    out.width = std::max(1, src.width / n);
    out.height = std::max(1, src.height / n);
    out.pixels.assign(static_cast<size_t>(out.width) * out.height * 4, 0);
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x) {
            double a = 0, c[3] = {0, 0, 0};
            int cnt = 0;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const int sx = std::min(x * n + i, src.width - 1), sy = std::min(y * n + j, src.height - 1);
                    const uint8_t *p = &src.pixels[(static_cast<size_t>(sy) * src.width + sx) * 4];
                    const double pa = p[3];
                    a += pa;
                    for (int k = 0; k < 3; ++k) c[k] += p[k] * pa;
                    ++cnt;
                }
            uint8_t *o = &out.pixels[(static_cast<size_t>(y) * out.width + x) * 4];
            for (int k = 0; k < 3; ++k) o[k] = static_cast<uint8_t>(a > 0 ? std::lround(c[k] / a) : 0);
            o[3] = static_cast<uint8_t>(std::lround(a / cnt));
        }
    return out;
}

// Bounding box of the pixels with any ink (alpha > 0). False if none.
bool ink_bounds(const BgraImage &img, int &x0, int &y0, int &x1, int &y1)
{
    x0 = img.width; y0 = img.height; x1 = -1; y1 = -1;
    for (int y = 0; y < img.height; ++y)
        for (int x = 0; x < img.width; ++x)
            if (img.pixels[(static_cast<size_t>(y) * img.width + x) * 4 + 3] > 0) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    return x1 >= 0;
}
} // namespace

void over_pixel(uint8_t *d, const uint8_t bgr[3], double a)
{
    if (a <= 0) return;
    if (a > 1) a = 1;
    if (d[3] == 255) {   // opaque destination (the common case)
        for (int k = 0; k < 3; ++k) d[k] = mix(d[k], bgr[k], a);
        return;
    }
    const double da = d[3] / 255.0, oa = a + da * (1 - a);
    for (int k = 0; k < 3; ++k) d[k] = static_cast<uint8_t>(std::lround((bgr[k] * a + d[k] * da * (1 - a)) / oa));
    d[3] = static_cast<uint8_t>(std::lround(oa * 255));
}

void blend_mask(BgraImage &dst, const BgraImage &mask, int x0, int y0, const uint8_t bgr[3], double opacity)
{
    if (mask.empty()) return;
    for (int y = 0; y < mask.height; ++y) {
        const int dy = y0 + y;
        if (dy < 0 || dy >= dst.height) continue;
        for (int x = 0; x < mask.width; ++x) {
            const int dx = x0 + x;
            if (dx < 0 || dx >= dst.width) continue;
            const uint8_t a = mask.pixels[(static_cast<size_t>(y) * mask.width + x) * 4 + 3];
            if (a == 0) continue;
            over_pixel(&dst.pixels[(static_cast<size_t>(dy) * dst.width + dx) * 4], bgr, a / 255.0 * opacity);
        }
    }
}

void draw_avatar_disc(BgraImage &f, int cx, int cy, int radius, const BgraImage &avatar, const uint8_t accent[3],
                      const BgraImage &initials)
{
    const int w = f.width, h = f.height;
    const double r = radius;
    // Profile picture prepared for "cover" fit into the circle's square.
    BgraImage av;
    double scale = 1, offx = 0, offy = 0;
    const bool have_av = !avatar.empty();
    if (have_av) {
        const double d = 2 * r;
        const int short_side = std::min(avatar.width, avatar.height);
        const int shrink = static_cast<int>(short_side / d / 1.5);   // keep >= ~1.5x before bilinear
        av = shrink >= 2 ? box_shrink(avatar, shrink) : avatar;
        scale = d / std::min(av.width, av.height);
        offx = (av.width - d / scale) / 2;
        offy = (av.height - d / scale) / 2;
    }
    const int x_lo = std::max(0, static_cast<int>(cx - r - 2)), x_hi = std::min(w - 1, static_cast<int>(cx + r + 2));
    const int y_lo = std::max(0, static_cast<int>(cy - r - 2)), y_hi = std::min(h - 1, static_cast<int>(cy + r + 2));
    for (int y = y_lo; y <= y_hi; ++y) {
        for (int x = x_lo; x <= x_hi; ++x) {
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            const double cov = std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5, 0.0, 1.0);
            if (cov <= 0) continue;
            uint8_t c[3] = {accent[0], accent[1], accent[2]};
            if (have_av) {
                uint8_t s[4];
                const double lx = x + 0.5 - (cx - r), ly = y + 0.5 - (cy - r);
                sample_bgra(av, lx / scale - 0.5 + offx, ly / scale - 0.5 + offy, s);
                const double sa = s[3] / 255.0;     // transparent picture -> accent shows through
                for (int k = 0; k < 3; ++k) c[k] = mix(c[k], s[k], sa);
            }
            over_pixel(&f.pixels[(static_cast<size_t>(y) * w + x) * 4], c, cov);
        }
    }
    if (!have_av && !initials.empty()) {
        int ix0, iy0, ix1, iy1;
        if (ink_bounds(initials, ix0, iy0, ix1, iy1)) {
            static const uint8_t white[3] = {255, 255, 255};
            const int iw = ix1 - ix0 + 1, ih = iy1 - iy0 + 1;
            blend_mask(f, initials, cx - iw / 2 - ix0, cy - ih / 2 - iy0, white);
        }
    }
}

BgraImage make_speaker_card(int w, int h, const CardParts &parts)
{
    BgraImage f;
    f.width = w;
    f.height = h;
    f.pixels.resize(static_cast<size_t>(w) * h * 4);

    // Background: soft dark vertical gradient (RGB 42,42,46 -> 24,24,27).
    for (int y = 0; y < h; ++y) {
        const double t = h > 1 ? static_cast<double>(y) / (h - 1) : 0.0;
        const uint8_t g = mix(42, 24, t), b = mix(46, 27, t);
        uint8_t *row = &f.pixels[static_cast<size_t>(y) * w * 4];
        for (int x = 0; x < w; ++x) {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = g;
            row[x * 4 + 3] = 255;
        }
    }

    const CardLayout L = card_layout(w, h);
    const double r = L.radius;
    const double ring = std::max(1.0, h * 0.004);   // faint outline around the circle

    // Outline ring (white at 14 %), drawn under the disc.
    const int x_lo = std::max(0, static_cast<int>(L.cx - r - ring - 2));
    const int x_hi = std::min(w - 1, static_cast<int>(L.cx + r + ring + 2));
    const int y_lo = std::max(0, static_cast<int>(L.cy - r - ring - 2));
    const int y_hi = std::min(h - 1, static_cast<int>(L.cy + r + ring + 2));
    for (int y = y_lo; y <= y_hi; ++y) {
        for (int x = x_lo; x <= x_hi; ++x) {
            const double dx = x + 0.5 - L.cx, dy = y + 0.5 - L.cy;
            const double dist = std::sqrt(dx * dx + dy * dy);
            uint8_t *d = &f.pixels[(static_cast<size_t>(y) * w + x) * 4];
            const double ring_cov = std::clamp(r + ring - dist + 0.5, 0.0, 1.0);
            if (ring_cov > 0)
                for (int k = 0; k < 3; ++k) d[k] = mix(d[k], 255, 0.14 * ring_cov);
        }
    }
    draw_avatar_disc(f, L.cx, L.cy, L.radius, parts.avatar, parts.accent, parts.initials);
    static const uint8_t white[3] = {255, 255, 255};
    if (!parts.name.empty()) blend_mask(f, parts.name, L.cx - parts.name.width / 2, L.name_top, white);
    return f;
}

std::string name_initials(const std::string &name)
{
    // Phone dial-ins are named by their number: show a phone instead of "4".
    bool letter = false, digit = false;
    for (unsigned char c : name) {
        if (c >= 0x80 || std::isalpha(c)) letter = true;
        else if (std::isdigit(c)) digit = true;
    }
    if (digit && !letter) return kPhoneGlyph;

    // Split on spaces (incl. no-break / ideographic spaces) and stop at trailers
    // such as "(he/him)", "[Host]", "| Acme" or "- Board".
    std::vector<std::string> words;
    std::string cur;
    for (size_t i = 0; i <= name.size();) {
        size_t sp = 0;
        if (i == name.size() || std::isspace(static_cast<unsigned char>(name[i]))) sp = 1;
        else if (name.compare(i, 2, "\xC2\xA0") == 0) sp = 2;
        else if (name.compare(i, 3, "\xE3\x80\x80") == 0) sp = 3;
        if (sp) {
            if (!cur.empty()) words.push_back(cur);
            cur.clear();
            i += sp;
            if (i > name.size()) break;
        } else {
            cur += name[i++];
        }
    }
    std::string first, last;
    for (std::string w : words) {
        // Drop leading quotes: "Ryan", 'Ryan', “Ryan”, ‘Ryan’.
        while (!w.empty() && (w[0] == '"' || w[0] == '\'')) w.erase(0, 1);
        while (w.size() >= 3 && static_cast<unsigned char>(w[0]) == 0xE2 && static_cast<unsigned char>(w[1]) == 0x80 &&
               static_cast<unsigned char>(w[2]) >= 0x98 && static_cast<unsigned char>(w[2]) <= 0x9F)
            w.erase(0, 3);
        if (w.empty()) continue;
        const unsigned char c0 = static_cast<unsigned char>(w[0]);
        if (c0 == '(' || c0 == '[' || c0 == '|' || w == "-" || w == "\xE2\x80\x93" || w == "\xE2\x80\x94") break;
        std::string cp;
        if (c0 < 0x80) {
            if (!std::isalnum(c0)) continue;   // "+1", quotes, "&" ...
            cp = static_cast<char>(std::toupper(c0));
        } else {
            // Decode the first code point; letters only (skip symbols, emoji, bad UTF-8).
            const size_t len = c0 >= 0xF0 && c0 <= 0xF4 ? 4 : c0 >= 0xE0 && c0 < 0xF0 ? 3 : c0 >= 0xC2 && c0 < 0xE0 ? 2 : 0;
            if (len == 0 || w.size() < len) continue;
            uint32_t u = c0 & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
            bool ok = true;
            for (size_t k = 1; k < len; ++k) {
                const unsigned char cc = static_cast<unsigned char>(w[k]);
                if ((cc & 0xC0) != 0x80) ok = false;
                u = (u << 6) | (cc & 0x3F);
            }
            if (!ok || (u >= 0x2000 && u <= 0x2BFF) || (u >= 0x3000 && u <= 0x303F) ||
                (u >= 0xFE00 && u <= 0xFE0F) || u >= 0x1F000 || u < 0xC0 || u == 0xD7 || u == 0xF7)
                continue;
            cp = w.substr(0, len);
        }
        if (first.empty()) first = cp;
        else last = cp;
    }
    if (first.empty()) return "?";
    return first + last;
}

void accent_for(const std::string &name, uint8_t bgr[3])
{
    // B, G, R
    static const uint8_t palette[8][3] = {
        {0xFF, 0x8C, 0x2D},   // blue    #2D8CFF
        {0xFF, 0x61, 0x7B},   // violet  #7B61FF
        {0x9D, 0xA9, 0x00},   // teal    #00A99D
        {0x4A, 0x99, 0xF2},   // orange  #F2994A
        {0x57, 0x57, 0xEB},   // red     #EB5757
        {0x60, 0xAE, 0x27},   // green   #27AE60
        {0x8A, 0x45, 0xD6},   // pink    #D6458A
        {0x7F, 0x67, 0x56},   // slate   #56677F
    };
    uint32_t hsh = 2166136261u;   // FNV-1a
    for (unsigned char c : name) { hsh ^= c; hsh *= 16777619u; }
    const uint8_t *p = palette[hsh % 8];
    bgr[0] = p[0]; bgr[1] = p[1]; bgr[2] = p[2];
}

#if defined(ZSN_WIN) && !defined(ZSN_FAKE_WIN32)
#include <windows.h>
#pragma comment(lib, "gdi32.lib")

bool render_text(const std::string &utf8, int px, int max_w, bool bold, BgraImage &out, bool symbol)
{
    out = BgraImage{};
    if (utf8.empty() || px <= 0 || max_w <= 0) return false;
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (n <= 1) return false;
    std::wstring text(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, text.data(), n);
    text.pop_back();

    // Draw 4x larger, then average down: smooth edges no matter how Windows
    // font smoothing is set (RDP sessions often turn it off).
    const int S = 4;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HFONT font = CreateFontW(-px * S, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, symbol ? L"Segoe UI Symbol" : L"Segoe UI");
    if (!font) {
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ old_font = SelectObject(dc, font);

    const UINT fmt = DT_SINGLELINE | DT_NOPREFIX;
    RECT m{0, 0, 0, 0};
    DrawTextW(dc, text.c_str(), -1, &m, fmt | DT_CALCRECT);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int pad = S * 2;
    int bw = std::min<int>(m.right - m.left, max_w * S) + 2 * pad;
    int bh = std::max<int>(tm.tmHeight, m.bottom - m.top);
    bw = (bw + S - 1) / S * S;
    bh = (bh + S - 1) / S * S;

    bool ok = false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bw;
    bi.bmiHeader.biHeight = -bh;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits && bw > 2 * pad) {
        HGDIOBJ old_bmp = SelectObject(dc, bmp);
        std::memset(bits, 0, static_cast<size_t>(bw) * bh * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT r{pad, 0, bw - pad, bh};
        DrawTextW(dc, text.c_str(), -1, &r, fmt | DT_CENTER | DT_TOP | DT_END_ELLIPSIS);
        GdiFlush();

        const uint8_t *src = static_cast<const uint8_t *>(bits);
        out.width = bw / S;
        out.height = bh / S;
        out.pixels.assign(static_cast<size_t>(out.width) * out.height * 4, 255);
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x) {
                int sum = 0;
                for (int j = 0; j < S; ++j)
                    for (int i = 0; i < S; ++i) {
                        const uint8_t *p = src + (static_cast<size_t>(y * S + j) * bw + (x * S + i)) * 4;
                        sum += std::max({p[0], p[1], p[2]});
                    }
                out.pixels[(static_cast<size_t>(y) * out.width + x) * 4 + 3] =
                    static_cast<uint8_t>(sum / (S * S));
            }
        ok = true;
        SelectObject(dc, old_bmp);
    }
    if (bmp) DeleteObject(bmp);
    SelectObject(dc, old_font);
    DeleteObject(font);
    DeleteDC(dc);
    if (!ok) out = BgraImage{};
    return ok;
}
#else
bool render_text(const std::string &, int, int, bool, BgraImage &out, bool)
{
    out = BgraImage{};
    return false;
}
#endif
