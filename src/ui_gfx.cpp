// Direct2D / DirectWrite drawing helpers. See ui_gfx.h.
#include "ui_gfx.h"

#if defined(_WIN32)

#include "speaker_card.h"   // accent_for

#include <algorithm>
#include <map>
#include <tuple>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace gfx {
namespace {

ID2D1Factory *g_d2d = nullptr;
IDWriteFactory *g_dw = nullptr;
ID2D1DCRenderTarget *g_rt = nullptr;
ID2D1SolidColorBrush *g_brush = nullptr;
std::wstring g_family[4];

template <class T> void release(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}

struct Fmt {
    IDWriteTextFormat *format = nullptr;
    IDWriteInlineObject *ellipsis = nullptr;
};
using FmtKey = std::tuple<int, int, int, int, bool, bool>;   // font, size*10, weight, align, wrap, vcenter
std::map<FmtKey, Fmt> g_formats;

std::wstring pick_family(std::initializer_list<const wchar_t *> names)
{
    IDWriteFontCollection *fc = nullptr;
    std::wstring found;
    if (g_dw && SUCCEEDED(g_dw->GetSystemFontCollection(&fc, FALSE)) && fc) {
        for (const wchar_t *n : names) {
            UINT32 i = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(fc->FindFamilyName(n, &i, &exists)) && exists) {
                found = n;
                break;
            }
        }
        fc->Release();
    }
    return found.empty() ? std::wstring(*(names.end() - 1)) : found;
}

const Fmt &format(const TextStyle &st)
{
    const FmtKey key{static_cast<int>(st.font), static_cast<int>(st.size * 10), st.weight, static_cast<int>(st.align),
                     st.wrap, st.vcenter};
    auto it = g_formats.find(key);
    if (it != g_formats.end()) return it->second;
    Fmt f;
    g_dw->CreateTextFormat(g_family[static_cast<int>(st.font)].c_str(), nullptr,
                           static_cast<DWRITE_FONT_WEIGHT>(st.weight), DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, st.size, L"en-us", &f.format);
    if (f.format) {
        f.format->SetTextAlignment(st.align == Align::Center  ? DWRITE_TEXT_ALIGNMENT_CENTER
                                   : st.align == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                              : DWRITE_TEXT_ALIGNMENT_LEADING);
        f.format->SetParagraphAlignment(st.vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        f.format->SetWordWrapping(st.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(f.format, &f.ellipsis)) && f.ellipsis) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            f.format->SetTrimming(&trim, f.ellipsis);
        }
    }
    if (!f.format) {   // don't remember a failure
        static Fmt none;
        return none;
    }
    return g_formats.emplace(key, f).first->second;
}

bool make_target()
{
    if (g_rt) return true;
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 0, 0,
        D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(g_d2d->CreateDCRenderTarget(&props, &g_rt)) || !g_rt) return false;
    if (FAILED(g_rt->CreateSolidColorBrush(D2D1::ColorF(0), &g_brush))) {
        release(g_rt);
        return false;
    }
    return true;
}

ID2D1SolidColorBrush *brush(uint32_t rgb, float alpha)
{
    g_brush->SetColor(D2D1::ColorF(rgb, alpha));
    return g_brush;
}

}  // namespace

bool init()
{
    if (g_d2d) return true;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown **>(&g_dw)))) {
        release(g_d2d);
        return false;
    }
    g_family[static_cast<int>(Font::Text)] = pick_family({L"Segoe UI Variable Text", L"Segoe UI"});
    g_family[static_cast<int>(Font::Display)] = pick_family({L"Segoe UI Variable Display", L"Segoe UI"});
    g_family[static_cast<int>(Font::Icons)] = pick_family({L"Segoe Fluent Icons", L"Segoe MDL2 Assets"});
    g_family[static_cast<int>(Font::Mono)] = pick_family({L"Cascadia Mono", L"Consolas"});
    return make_target();
}

void shutdown()
{
    for (auto &kv : g_formats) {
        release(kv.second.ellipsis);
        release(kv.second.format);
    }
    g_formats.clear();
    release(g_brush);
    release(g_rt);
    release(g_dw);
    release(g_d2d);
}

float text_width(const std::wstring &s, const TextStyle &st)
{
    if (!g_dw || s.empty()) return 0;
    TextStyle one = st;
    one.wrap = false;
    IDWriteTextLayout *l = nullptr;
    if (FAILED(g_dw->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), format(one).format, 10000, 1000, &l)) || !l)
        return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}

float text_height(const std::wstring &s, const TextStyle &st, float max_width)
{
    if (!g_dw) return st.size * 1.35f;
    TextStyle w = st;
    w.wrap = true;
    w.vcenter = false;
    IDWriteTextLayout *l = nullptr;
    const std::wstring t = s.empty() ? L" " : s;
    if (FAILED(g_dw->CreateTextLayout(t.c_str(), static_cast<UINT32>(t.size()), format(w).format, max_width, 10000, &l)) || !l)
        return st.size * 1.35f;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.height;
}

// ---- Canvas ---------------------------------------------------------------------

bool Canvas::begin(HDC target, const RECT &rc, int dpi)
{
    m_on = false;
    m_icons.clear();
    if (!g_d2d || !make_target()) return false;
    m_target = target;
    m_rc = rc;
    m_dpi = dpi;
    const int w = std::max(1, static_cast<int>(rc.right - rc.left)), h = std::max(1, static_cast<int>(rc.bottom - rc.top));
    m_mem = CreateCompatibleDC(target);
    m_bmp = CreateCompatibleBitmap(target, w, h);
    m_old = SelectObject(m_mem, m_bmp);
    RECT local{0, 0, w, h};
    if (FAILED(g_rt->BindDC(m_mem, &local))) {
        SelectObject(m_mem, m_old);
        DeleteObject(m_bmp);
        DeleteDC(m_mem);
        return false;
    }
    g_rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
    g_rt->BeginDraw();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    m_on = true;
    return true;
}

void Canvas::end()
{
    if (!m_on) return;
    m_on = false;
    if (g_rt->EndDraw() == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        release(g_brush);
        release(g_rt);   // made again on the next paint; this frame is lost, so paint again
        if (HWND w = WindowFromDC(m_target)) InvalidateRect(w, nullptr, FALSE);
        SelectObject(m_mem, m_old);
        DeleteObject(m_bmp);
        DeleteDC(m_mem);
        m_mem = nullptr;
        m_bmp = nullptr;
        return;
    }
    const float k = m_dpi / 96.0f;
    for (const Icon &i : m_icons)
        DrawIconEx(m_mem, static_cast<int>(i.r.left * k + 0.5f), static_cast<int>(i.r.top * k + 0.5f), i.icon,
                   static_cast<int>(width(i.r) * k + 0.5f), static_cast<int>(height(i.r) * k + 0.5f), 0, nullptr,
                   DI_NORMAL);
    const int w = static_cast<int>(m_rc.right - m_rc.left), h = static_cast<int>(m_rc.bottom - m_rc.top);
    BitBlt(m_target, static_cast<int>(m_rc.left), static_cast<int>(m_rc.top), w, h, m_mem, 0, 0, SRCCOPY);
    SelectObject(m_mem, m_old);
    DeleteObject(m_bmp);
    DeleteDC(m_mem);
    m_mem = nullptr;
    m_bmp = nullptr;
}

void Canvas::clear(uint32_t rgb) { g_rt->Clear(D2D1::ColorF(rgb)); }

void Canvas::fill(const Rect &r, uint32_t rgb, float alpha) { g_rt->FillRectangle(r, brush(rgb, alpha)); }

void Canvas::round(const Rect &r, float radius, uint32_t rgb, float alpha)
{
    g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush(rgb, alpha));
}

void Canvas::outline(const Rect &r, float radius, uint32_t rgb, float stroke, float alpha)
{
    const float h = stroke / 2;
    g_rt->DrawRoundedRectangle(D2D1::RoundedRect(inset(r, h, h), radius, radius), brush(rgb, alpha), stroke);
}

void Canvas::circle(float cx, float cy, float radius, uint32_t rgb, float alpha)
{
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush(rgb, alpha));
}

void Canvas::ring(float cx, float cy, float radius, uint32_t rgb, float stroke, float alpha)
{
    g_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush(rgb, alpha), stroke);
}

void Canvas::line(float x1, float y1, float x2, float y2, uint32_t rgb, float stroke, float alpha)
{
    g_rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush(rgb, alpha), stroke);
}

void Canvas::text(const std::wstring &s, const Rect &r, const TextStyle &st, uint32_t rgb, float alpha)
{
    if (s.empty()) return;
    const Fmt &f = format(st);
    if (!f.format) return;
    g_rt->DrawText(s.c_str(), static_cast<UINT32>(s.size()), f.format, r, brush(rgb, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Canvas::icon(wchar_t g, const Rect &r, float size, uint32_t rgb, float alpha)
{
    TextStyle st;
    st.size = size;
    st.font = Font::Icons;
    st.align = Align::Center;
    const wchar_t s[2] = {g, 0};
    const Fmt &f = format(st);
    if (!f.format) return;
    g_rt->DrawText(s, 1, f.format, r, brush(rgb, alpha), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

void Canvas::hicon(HICON icon, const Rect &r)
{
    if (icon) m_icons.push_back({icon, r});
}

void Canvas::clip(const Rect &r) { g_rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED); }
void Canvas::unclip() { g_rt->PopAxisAlignedClip(); }

// ---- shared pieces ----------------------------------------------------------------

void draw_focus(Canvas &c, const ui::Palette &p, const Rect &r, float radius)
{
    c.outline(inset(r, -3, -3), radius + 3, p.text, 2);
}

void draw_button(Canvas &c, const ui::Palette &p, const Rect &r, const std::wstring &label, wchar_t g, Btn kind,
                 const BtnState &s)
{
    uint32_t bg = p.btn, fg = p.text, line = p.btn_line;
    switch (kind) {
    case Btn::Primary:
        bg = s.hot ? p.accent_hover : p.accent;
        fg = p.accent_text;
        line = bg;
        break;
    case Btn::Danger:
        bg = s.hot ? p.danger_hover : p.danger;
        fg = 0xFFFFFF;
        line = bg;
        break;
    case Btn::Secondary:
        bg = s.hot ? p.btn_hover : p.btn;
        break;
    case Btn::Subtle:
        bg = p.nav_hover;
        fg = p.accent;
        break;
    }
    float alpha = s.pressed ? 0.85f : 1.0f;
    if (!s.enabled) {
        alpha = 0.45f;
        if (kind == Btn::Subtle) fg = p.dim;
    }
    if (kind != Btn::Subtle || s.hot) {
        c.round(r, 4, bg, kind == Btn::Subtle ? 1.0f : alpha);
        if (kind == Btn::Secondary) c.outline(r, 4, line, 1, alpha);
    }
    TextStyle st = ts(14, kind == Btn::Primary || kind == Btn::Danger ? 600 : 400, Align::Left);
    const float tw = text_width(label, st), iw = g ? 14.0f + 8.0f : 0.0f;
    const float x = r.left + (width(r) - tw - iw) / 2;
    if (g) c.icon(g, xywh(x, r.top, 14, height(r)), 12, fg, alpha);
    c.text(label, D2D1::RectF(x + iw, r.top, r.right, r.bottom - 1), st, fg, alpha);
    if (s.focus) draw_focus(c, p, r, 4);
}

void pill_colors(const ui::Palette &p, ui::Phase phase, uint32_t &bg, uint32_t &fg, uint32_t &dot)
{
    using ui::Phase;
    switch (phase) {
    case Phase::Live: bg = p.live_bg; fg = p.live_fg; dot = p.green; break;
    case Phase::Test: bg = p.test_bg; fg = p.test_fg; dot = p.accent; break;
    case Phase::Failed: bg = p.err_bg; fg = p.err_fg; dot = p.red; break;
    case Phase::Starting:
    case Phase::Waiting:
    case Phase::Leaving: bg = p.wait_bg; fg = p.wait_fg; dot = p.amber; break;
    default: bg = p.off_bg; fg = p.off_fg; dot = p.gray; break;
    }
}

uint32_t dot_color(const ui::Palette &p, ui::Phase phase)
{
    uint32_t bg, fg, dot;
    pill_colors(p, phase, bg, fg, dot);
    return dot;
}

float draw_pill(Canvas &c, const ui::Palette &p, float x, float y, ui::Phase phase, float size)
{
    const char *t = ui::pill_text(phase);
    std::wstring label;
    for (const char *q = *t ? t : "OFF"; *q; ++q) label += static_cast<wchar_t>(*q);
    uint32_t bg, fg, dot;
    pill_colors(p, phase, bg, fg, dot);
    const TextStyle st = ts(size, 700);
    const float h = size + 11, tw = text_width(label, st), w = tw + 30;
    c.round(xywh(x, y, w, h), h / 2, bg);
    c.circle(x + 12, y + h / 2, 3.5f, dot);
    c.text(label, xywh(x + 20, y, tw + 4, h), st, fg);
    return w;
}

void draw_avatar(Canvas &c, const ui::Palette &p, float cx, float cy, float radius, const std::string &name,
                 const std::string &initials, wchar_t g, uint32_t ring)
{
    if (ring) {
        c.circle(cx, cy, radius + 5, ring);
        c.circle(cx, cy, radius + 3, p.avatar_ring);
    }
    if (initials.empty()) {
        c.circle(cx, cy, radius, p.badge);
        if (g) c.icon(g, D2D1::RectF(cx - radius, cy - radius, cx + radius, cy + radius), radius * 0.8f, p.sub);
        return;
    }
    uint8_t bgr[3];
    accent_for(name, bgr);
    const uint32_t col = (static_cast<uint32_t>(bgr[2]) << 16) | (static_cast<uint32_t>(bgr[1]) << 8) | bgr[0];
    c.circle(cx, cy, radius, col);
    std::wstring w;
    const int n = MultiByteToWideChar(CP_UTF8, 0, initials.data(), static_cast<int>(initials.size()), nullptr, 0);
    w.resize(static_cast<size_t>(n));
    if (n) MultiByteToWideChar(CP_UTF8, 0, initials.data(), static_cast<int>(initials.size()), &w[0], n);
    TextStyle st = ts(radius * 0.78f, 600, Align::Center);
    st.font = Font::Display;
    c.text(w, D2D1::RectF(cx - radius, cy - radius, cx + radius, cy + radius - radius * 0.06f), st, 0xFFFFFF);
}

}  // namespace gfx

#endif
