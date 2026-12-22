#include "chat_overlay.h"
#include "platform.h"
#include "speaker_card.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

ChatLayout chat_layout(int w, int h, double zoom)
{
    // Everything scales with the height (so 4:3 / portrait video gets the same bubble) and the zoom.
    zoom = std::clamp(zoom, 0.25, 4.0);
    auto px = [h, zoom](double f, int lo) { return std::max(lo, static_cast<int>(std::lround(h * f * zoom))); };
    ChatLayout L;
    L.margin = px(0.030, 2);
    L.gap = px(0.011, 1);
    L.width = std::max(40, std::min(px(0.64, 40), w - 2 * L.margin));   // big zoom: no wider than the frame
    L.pad = px(0.017, 2);
    L.corner = px(0.016, 2);
    L.avatar_r = px(0.026, 4);
    L.initials_px = std::max(6, static_cast<int>(std::lround(L.avatar_r * 0.82)));
    L.name_px = px(0.024, 6);
    L.text_px = px(0.029, 7);
    L.line_gap = px(0.003, 0);
    L.text_x = L.pad + 2 * L.avatar_r + static_cast<int>(std::lround(L.pad * 0.9));
    L.text_max_w = std::max(16, L.width - L.text_x - L.pad);
    L.max_lines = 4;
    return L;
}

namespace {
inline uint8_t mix8(uint8_t a, uint8_t b, double t) { return static_cast<uint8_t>(std::lround(a + (b - a) * t)); }

// Signed distance from (px, py) to a w x h rounded rectangle at the origin (< 0 inside).
double rounded_rect_sd(double px, double py, double w, double h, double r)
{
    const double qx = std::fabs(px - w / 2) - (w / 2 - r);
    const double qy = std::fabs(py - h / 2) - (h / 2 - r);
    const double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - r;
}

// Paint a straight-alpha image over dst at (x0, y0) with an extra opacity.
void draw_over(BgraImage &dst, const BgraImage &src, int x0, int y0, double opacity)
{
    if (src.empty() || opacity <= 0) return;
    const double opa = std::min(1.0, opacity);
    for (int y = 0; y < src.height; ++y) {
        const int dy = y0 + y;
        if (dy < 0 || dy >= dst.height) continue;
        for (int x = 0; x < src.width; ++x) {
            const int dx = x0 + x;
            if (dx < 0 || dx >= dst.width) continue;
            const uint8_t *s = &src.pixels[(static_cast<size_t>(y) * src.width + x) * 4];
            if (s[3] == 0) continue;
            uint8_t *d = &dst.pixels[(static_cast<size_t>(dy) * dst.width + dx) * 4];
            if (d[3] == 0) {   // empty spot (the usual case): plain copy
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = static_cast<uint8_t>(s[3] * opa + 0.5);
                continue;
            }
            over_pixel(d, s, s[3] / 255.0 * opacity);
        }
    }
}

inline double ease_out(double t)   // cubic
{
    t = std::clamp(t, 0.0, 1.0);
    const double u = 1 - t;
    return 1 - u * u * u;
}

inline int even_down(int v) { return v & ~1; }
} // namespace

BgraImage make_chat_bubble(const ChatLayout &L, const ChatBubbleParts &p)
{
    const int text_h = (p.name.empty() ? 0 : p.name.height) + (p.text.empty() ? 0 : L.line_gap + p.text.height);
    const int inner = std::max(2 * L.avatar_r, text_h);
    BgraImage b;
    b.width = L.width;
    b.height = inner + 2 * L.pad;
    b.pixels.assign(static_cast<size_t>(b.width) * b.height * 4, 0);

    // Background: dark grey at 88 %, with a faint light edge so it reads on dark video too.
    const double border = std::max(1.0, L.corner * 0.09);
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            const double sd = rounded_rect_sd(x + 0.5, y + 0.5, b.width, b.height, L.corner);
            const double cov = std::clamp(0.5 - sd, 0.0, 1.0);
            if (cov <= 0) continue;
            uint8_t *d = &b.pixels[(static_cast<size_t>(y) * b.width + x) * 4];
            const double edge = std::clamp(sd + border + 0.5, 0.0, 1.0);   // 1 on the rim
            d[0] = mix8(36, 255, 0.10 * edge);
            d[1] = mix8(32, 255, 0.10 * edge);
            d[2] = mix8(30, 255, 0.10 * edge);
            d[3] = static_cast<uint8_t>(std::lround(255 * 0.88 * cov));
        }

    draw_avatar_disc(b, L.pad + L.avatar_r, L.pad + L.avatar_r, L.avatar_r, p.avatar, p.accent, p.initials);

    // Name in a light tint of the person's colour, message in near-white.
    uint8_t name_c[3], text_c[3] = {245, 242, 240};
    for (int k = 0; k < 3; ++k) name_c[k] = mix8(p.accent[k], 255, 0.45);
    const int tx = L.text_x - std::max(1, L.text_px / 10);   // render_text pads its masks a little
    int ty = L.pad;
    if (text_h < 2 * L.avatar_r) ty += (2 * L.avatar_r - text_h) / 2;   // short message: centre on the avatar
    if (!p.name.empty()) {
        blend_mask(b, p.name, tx, ty, name_c);
        ty += p.name.height + L.line_gap;
    }
    if (!p.text.empty()) blend_mask(b, p.text, tx, ty, text_c);
    return b;
}

// ---- ChatFeed ------------------------------------------------------------------

void ChatFeed::add(const std::string &id, BgraImage bubble, int64_t now_ms)
{
    if (!id.empty() && replace(id, bubble)) return;
    Item it;
    it.id = id;
    it.bubble = std::move(bubble);
    it.added_ms = now_ms;
    m_items.push_back(std::move(it));
    // Too many on screen: the oldest ones fade out now.
    int live = 0;
    for (const Item &i : m_items) live += i.fade_from_ms == 0;
    for (Item &i : m_items) {
        if (live <= std::max(1, m_s.max_shown)) break;
        if (i.fade_from_ms == 0) {
            i.fade_from_ms = now_ms;
            --live;
        }
    }
    // Safety cap (many messages in a burst).
    while (m_items.size() > static_cast<size_t>(std::max(1, m_s.max_shown)) * 3) m_items.erase(m_items.begin());
    ++m_version;
}

bool ChatFeed::replace(const std::string &id, BgraImage bubble)
{
    for (Item &i : m_items)
        if (i.id == id && i.fade_from_ms == 0) {
            i.bubble = std::move(bubble);
            ++m_version;
            return true;
        }
    return false;
}

bool ChatFeed::remove(const std::string &id, int64_t now_ms)
{
    for (Item &i : m_items)
        if (i.id == id && i.fade_from_ms == 0) {
            i.fade_from_ms = now_ms;
            ++m_version;
            return true;
        }
    return false;
}

std::vector<ChatFeed::Shown> ChatFeed::visible(int64_t now_ms)
{
    const int fin = std::max(1, m_s.fade_in_ms), fout = std::max(1, m_s.fade_out_ms);
    for (Item &i : m_items)
        if (i.fade_from_ms == 0 && now_ms - i.added_ms >= m_s.show_ms) {
            i.fade_from_ms = i.added_ms + m_s.show_ms;
            ++m_version;
        }
    const size_t before = m_items.size();
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                                 [&](const Item &i) { return i.fade_from_ms != 0 && now_ms - i.fade_from_ms >= fout; }),
                  m_items.end());
    if (m_items.size() != before) ++m_version;

    std::vector<Shown> out;
    for (const Item &i : m_items) {
        const double in = ease_out(static_cast<double>(now_ms - i.added_ms) / fin);
        const double rest = i.fade_from_ms ? 1 - static_cast<double>(now_ms - i.fade_from_ms) / fout : 1.0;
        const double outv = std::clamp(rest, 0.0, 1.0);
        Shown s;
        s.bubble = &i.bubble;
        s.opacity = std::min(in, outv);
        s.grow = in * ease_out(outv);   // a leaving bubble's space closes up smoothly
        out.push_back(s);
    }
    return out;
}

bool ChatFeed::animating(int64_t now_ms) const
{
    for (const Item &i : m_items) {
        if (now_ms - i.added_ms < m_s.fade_in_ms) return true;
        if (i.fade_from_ms && now_ms >= i.fade_from_ms) return true;
    }
    return false;
}

// ---- Composition -----------------------------------------------------------------

ChatSprite compose_chat(int w, int h, const ChatLayout &L, const std::vector<ChatFeed::Shown> &shown)
{
    ChatSprite out;
    if (shown.empty() || w <= 0 || h <= 0) return out;
    struct Place { const ChatFeed::Shown *s; int top; };
    std::vector<Place> places;
    double cursor = h - L.margin;   // bottom of the next (older) bubble
    for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
        if (!it->bubble || it->bubble->empty() || it->opacity <= 0.003) continue;
        // A bubble that is popping up (or closing) rises from just below the
        // one under it, so neighbours never overlap.
        const int bh = it->bubble->height;
        const int top = static_cast<int>(std::lround(cursor - (bh + L.gap) * it->grow + L.gap));
        if (top < 0) break;   // no room for older ones (very tall stack)
        places.push_back({&*it, top});
        cursor -= (bh + L.gap) * it->grow;
    }
    if (places.empty()) return out;
    int top = h, bottom = 0, width = 0;
    for (const Place &p : places) {
        top = std::min(top, p.top);
        bottom = std::max(bottom, p.top + p.s->bubble->height);
        width = std::max(width, p.s->bubble->width);
    }
    top = even_down(std::max(0, top));
    bottom = std::min(h, bottom + (bottom & 1));
    out.x = even_down(std::max(0, L.margin));
    width = std::min(width + (width & 1), w - out.x);
    if (bottom <= top || width <= 0) return out;
    out.y = top;
    out.image.width = width;
    out.image.height = bottom - top;
    out.image.pixels.assign(static_cast<size_t>(out.image.width) * out.image.height * 4, 0);
    for (auto it = places.rbegin(); it != places.rend(); ++it)   // oldest first, newer ones on top
        draw_over(out.image, *it->s->bubble, 0, it->top - top, it->s->opacity);
    return out;
}

ChatSprite fit_sprite(const ChatSprite &s, int from_w, int from_h, int to_w, int to_h)
{
    if (s.image.empty() || (from_w == to_w && from_h == to_h) || from_w <= 0 || from_h <= 0) return s;
    const double scale = std::min(static_cast<double>(to_w) / from_w, static_cast<double>(to_h) / from_h);
    ChatSprite o;
    BgraImage &im = o.image;
    im.width = std::max(2, static_cast<int>(std::lround(s.image.width * scale)));
    im.height = std::max(2, static_cast<int>(std::lround(s.image.height * scale)));
    im.width += im.width & 1;
    im.height += im.height & 1;
    im.pixels.resize(static_cast<size_t>(im.width) * im.height * 4);
    const double sx = static_cast<double>(s.image.width) / im.width, sy = static_cast<double>(s.image.height) / im.height;
    for (int y = 0; y < im.height; ++y)
        for (int x = 0; x < im.width; ++x)
            sample_bgra(s.image, (x + 0.5) * sx - 0.5, (y + 0.5) * sy - 0.5,
                        &im.pixels[(static_cast<size_t>(y) * im.width + x) * 4]);
    const int below = from_h - (s.y + s.image.height);   // distance from the bottom edge
    o.x = even_down(static_cast<int>(std::lround(s.x * scale)));
    o.y = even_down(std::max(0, to_h - static_cast<int>(std::lround(below * scale)) - im.height));
    return o;
}

YuvSprite to_yuv_sprite(const ChatSprite &s, bool bt709)
{
    YuvSprite o;
    if (s.image.empty()) return o;
    o.x = even_down(s.x);
    o.y = even_down(s.y);
    o.w = (s.image.width + 1) & ~1;
    o.h = (s.image.height + 1) & ~1;
    // Limited-range BT.709 / BT.601 in 16.16 fixed point.
    const double kr = bt709 ? 0.2126 : 0.299, kb = bt709 ? 0.0722 : 0.114, kg = 1 - kr - kb;
    auto fx = [](double v) { return static_cast<int64_t>(std::llround(v * 65536)); };
    const double ys = 219.0 / 255, cs = 224.0 / 255;
    const int64_t yr = fx(kr * ys), yg = fx(kg * ys), yb = fx(kb * ys);
    const int64_t ur = fx(-kr * cs / (2 * (1 - kb))), ug = fx(-kg * cs / (2 * (1 - kb))), ub = fx(cs / 2);
    const int64_t vr = fx(cs / 2), vg = fx(-kg * cs / (2 * (1 - kr))), vb = fx(-kb * cs / (2 * (1 - kr)));
    o.y_plane.assign(static_cast<size_t>(o.w) * o.h, 16);
    o.a.assign(static_cast<size_t>(o.w) * o.h, 0);
    const int cw = o.w / 2, ch = o.h / 2;
    o.u.assign(static_cast<size_t>(cw) * ch, 128);
    o.v.assign(static_cast<size_t>(cw) * ch, 128);
    o.ca.assign(static_cast<size_t>(cw) * ch, 0);
    static const uint8_t none[4] = {0, 0, 0, 0};
    auto px = [&](int x, int y) -> const uint8_t * {
        if (x >= s.image.width || y >= s.image.height) return none;
        return &s.image.pixels[(static_cast<size_t>(y) * s.image.width + x) * 4];
    };
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            const uint8_t *p = px(x, y);
            const size_t k = static_cast<size_t>(y) * o.w + x;
            o.a[k] = p[3];
            if (p[3] == 0) continue;
            o.y_plane[k] = static_cast<uint8_t>(16 + ((yr * p[2] + yg * p[1] + yb * p[0] + 32768) >> 16));
        }
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            int64_t sa = 0, su = 0, sv = 0;
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const uint8_t *p = px(2 * x + i, 2 * y + j);
                    if (p[3] == 0) continue;
                    su += p[3] * (ur * p[2] + ug * p[1] + ub * p[0]);
                    sv += p[3] * (vr * p[2] + vg * p[1] + vb * p[0]);
                    sa += p[3];
                }
            const size_t k = static_cast<size_t>(y) * cw + x;
            o.ca[k] = static_cast<uint8_t>((sa + 2) / 4);
            if (sa > 0) {
                const double d = static_cast<double>(sa) * 65536;
                o.u[k] = static_cast<uint8_t>(std::clamp(128L + std::lround(su / d), 16L, 240L));
                o.v[k] = static_cast<uint8_t>(std::clamp(128L + std::lround(sv / d), 16L, 240L));
            }
        }
    return o;
}

void blend_i420(uint8_t *yp, uint8_t *up, uint8_t *vp, int w, int h, const YuvSprite &s)
{
    if (s.empty() || !yp || !up || !vp) return;
    auto blend = [](uint8_t &d, uint8_t src, uint8_t a) {
        if (a == 0) return;
        d = static_cast<uint8_t>((d * (255 - a) + src * a + 127) / 255);
    };
    for (int y = 0; y < s.h; ++y) {
        const int fy = s.y + y;
        if (fy < 0 || fy >= h) continue;
        for (int x = 0; x < s.w; ++x) {
            const int fx = s.x + x;
            if (fx < 0 || fx >= w) continue;
            const size_t k = static_cast<size_t>(y) * s.w + x;
            blend(yp[static_cast<size_t>(fy) * w + fx], s.y_plane[k], s.a[k]);
        }
    }
    const int cw = w / 2, chh = h / 2, sw = s.w / 2, sh = s.h / 2;
    for (int y = 0; y < sh; ++y) {
        const int fy = s.y / 2 + y;
        if (fy < 0 || fy >= chh) continue;
        for (int x = 0; x < sw; ++x) {
            const int fx = s.x / 2 + x;
            if (fx < 0 || fx >= cw) continue;
            const size_t k = static_cast<size_t>(y) * sw + x;
            blend(up[static_cast<size_t>(fy) * cw + fx], s.u[k], s.ca[k]);
            blend(vp[static_cast<size_t>(fy) * cw + fx], s.v[k], s.ca[k]);
        }
    }
}

void blend_bgra(uint8_t *bgra, int w, int h, int stride, const ChatSprite &s)
{
    if (s.image.empty() || !bgra) return;
    for (int y = 0; y < s.image.height; ++y) {
        const int fy = s.y + y;
        if (fy < 0 || fy >= h) continue;
        for (int x = 0; x < s.image.width; ++x) {
            const int fx = s.x + x;
            if (fx < 0 || fx >= w) continue;
            const uint8_t *p = &s.image.pixels[(static_cast<size_t>(y) * s.image.width + x) * 4];
            if (p[3] == 0) continue;
            over_pixel(bgra + static_cast<size_t>(fy) * stride + static_cast<size_t>(fx) * 4, p, p[3] / 255.0);
        }
    }
}

std::string chat_log_text(const std::string &in, size_t max_chars)
{
    std::string out;
    size_t chars = 0;
    bool space = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            space = !out.empty();
            continue;
        }
        if ((c & 0xC0) != 0x80) {   // start of a code point
            if (chars >= max_chars) {
                out += "\xE2\x80\xA6";   // ...
                return out;
            }
            if (space) {
                out += ' ';
                ++chars;
                space = false;
            }
            ++chars;
        }
        out += static_cast<char>(c);
    }
    return out;
}

#if defined(ZSN_WIN) && !defined(ZSN_FAKE_WIN32)
#include <windows.h>
#pragma comment(lib, "gdi32.lib")

bool render_text_block(const std::string &utf8, int px, int max_w, int max_lines, BgraImage &out)
{
    out = BgraImage{};
    if (utf8.empty() || px <= 0 || max_w <= 0 || max_lines <= 0) return false;
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (n <= 1) return false;
    std::wstring text(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, text.data(), n);
    text.pop_back();
    while (!text.empty() && iswspace(text.back())) text.pop_back();
    size_t lead = 0;
    while (lead < text.size() && iswspace(text[lead])) ++lead;
    text.erase(0, lead);
    if (text.empty()) return false;

    // Draw 4x larger, then average down (smooth edges even with font smoothing off).
    const int S = 4;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HFONT font = CreateFontW(-px * S, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (!font) {
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ old_font = SelectObject(dc, font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int line_h = std::max<int>(1, tm.tmHeight);
    const UINT fmt = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX | DT_LEFT | DT_TOP | DT_EXPANDTABS;
    const int wrap_w = max_w * S;
    auto measure = [&](const std::wstring &t, int &width) -> int {
        RECT m{0, 0, wrap_w, 0};
        DrawTextW(dc, t.c_str(), static_cast<int>(t.size()), &m, fmt | DT_CALCRECT);
        width = static_cast<int>(m.right - m.left);
        return static_cast<int>((m.bottom - m.top + line_h - 1) / line_h);   // lines
    };
    int width = 0;
    if (measure(text, width) > max_lines) {
        // Too long: keep the longest start that still fits with "..." at the end.
        size_t lo = 0, hi = text.size();   // a start of length lo fits
        std::wstring best = L"\u2026";
        while (lo < hi) {
            const size_t mid = (lo + hi + 1) / 2;
            size_t cut = mid;
            if (cut < text.size() && IS_LOW_SURROGATE(text[cut])) --cut;   // don't split an emoji
            std::wstring t = text.substr(0, cut);
            while (!t.empty() && iswspace(t.back())) t.pop_back();
            t += L"\u2026";
            int tw = 0;
            if (measure(t, tw) <= max_lines) {
                best = t;
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }
        text = best;
    }
    const int lines = std::min(max_lines, measure(text, width));
    const int pad = S * 2;
    int bw = std::min(width, wrap_w) + 2 * pad;
    int bh = lines * line_h;
    bw = (bw + S - 1) / S * S;
    bh = (bh + S - 1) / S * S;
    const int dib_w = (wrap_w + 2 * pad + S - 1) / S * S;   // full width, so the wrap matches the measure

    bool ok = false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = dib_w;
    bi.bmiHeader.biHeight = -bh;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits && bh > 0) {
        HGDIOBJ old_bmp = SelectObject(dc, bmp);
        std::memset(bits, 0, static_cast<size_t>(dib_w) * bh * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT r{pad, 0, pad + wrap_w, bh};
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &r, fmt);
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
                        const uint8_t *p = src + (static_cast<size_t>(y * S + j) * dib_w + (x * S + i)) * 4;
                        sum += std::max({p[0], p[1], p[2]});
                    }
                out.pixels[(static_cast<size_t>(y) * out.width + x) * 4 + 3] = static_cast<uint8_t>(sum / (S * S));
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
bool render_text_block(const std::string &, int, int, int, BgraImage &out)
{
    out = BgraImage{};
    return false;
}
#endif
