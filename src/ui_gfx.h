#pragma once
// Direct2D / DirectWrite drawing for the settings window and the tray pop-up
// (Windows only): anti-aliased rounded shapes, Segoe UI text, Fluent icon
// glyphs, and the shared pieces (buttons, pills, avatars) in both themes.
//
// Everything is drawn in 96-dpi units ("DIPs"); Canvas scales to the window's DPI.
#if defined(_WIN32)

#include "ui_model.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <string>
#include <vector>

namespace gfx {

bool init();   // false if Direct2D/DirectWrite aren't available
void shutdown();

using Rect = D2D1_RECT_F;
inline Rect xywh(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }
inline Rect inset(const Rect &r, float dx, float dy) { return D2D1::RectF(r.left + dx, r.top + dy, r.right - dx, r.bottom - dy); }
inline float width(const Rect &r) { return r.right - r.left; }
inline float height(const Rect &r) { return r.bottom - r.top; }
inline bool contains(const Rect &r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

enum class Font { Text, Display, Icons, Mono };
enum class Align { Left, Center, Right };

struct TextStyle {
    float size = 14;
    int weight = 400;   // 400 normal, 600 semibold, 700 bold
    Font font = Font::Text;
    Align align = Align::Left;
    bool wrap = false;      // false: one line, cut with "..."
    bool vcenter = true;    // false: top-aligned
};
inline TextStyle ts(float size, int weight = 400, Align a = Align::Left)
{
    TextStyle t;
    t.size = size;
    t.weight = weight;
    t.align = a;
    return t;
}

// Width / wrapped height of text in DIPs.
float text_width(const std::wstring &s, const TextStyle &st);
float text_height(const std::wstring &s, const TextStyle &st, float max_width);

// Draws one window's paint: begin() in WM_PAINT, draw, end(). Off-screen, so no flicker.
class Canvas {
public:
    bool begin(HDC target, const RECT &client_px, int dpi);
    void end();

    void clear(uint32_t rgb);
    void fill(const Rect &r, uint32_t rgb, float alpha = 1);
    void round(const Rect &r, float radius, uint32_t rgb, float alpha = 1);
    void outline(const Rect &r, float radius, uint32_t rgb, float stroke = 1, float alpha = 1);
    void circle(float cx, float cy, float radius, uint32_t rgb, float alpha = 1);
    void ring(float cx, float cy, float radius, uint32_t rgb, float stroke, float alpha = 1);
    void line(float x1, float y1, float x2, float y2, uint32_t rgb, float stroke = 1, float alpha = 1);
    void text(const std::wstring &s, const Rect &r, const TextStyle &st, uint32_t rgb, float alpha = 1);
    // A Segoe Fluent Icons / MDL2 glyph centred in r.
    void icon(wchar_t glyph, const Rect &r, float size, uint32_t rgb, float alpha = 1);
    // A Windows icon (drawn with GDI after the Direct2D pass, so it ends up on top).
    void hicon(HICON icon, const Rect &r);
    void clip(const Rect &r);
    void unclip();

    float scale() const { return m_dpi / 96.0f; }

private:
    HDC m_target = nullptr, m_mem = nullptr;
    HBITMAP m_bmp = nullptr;
    HGDIOBJ m_old = nullptr;
    RECT m_rc{};
    int m_dpi = 96;
    bool m_on = false;
    struct Icon { HICON icon; Rect r; };
    std::vector<Icon> m_icons;
};

// ---- shared pieces ------------------------------------------------------------

enum class Btn { Primary, Secondary, Danger, Subtle };
struct BtnState {
    bool hot = false, pressed = false, enabled = true, focus = false;
};
void draw_button(Canvas &c, const ui::Palette &p, const Rect &r, const std::wstring &label, wchar_t glyph, Btn kind,
                 const BtnState &s);
// Keyboard focus ring around r.
void draw_focus(Canvas &c, const ui::Palette &p, const Rect &r, float radius);
// "LIVE" etc. Returns the width used. x/y = left/top.
float draw_pill(Canvas &c, const ui::Palette &p, float x, float y, ui::Phase phase, float size = 11);
// The pill's colours for a phase: background, text, dot.
void pill_colors(const ui::Palette &p, ui::Phase phase, uint32_t &bg, uint32_t &fg, uint32_t &dot);
uint32_t dot_color(const ui::Palette &p, ui::Phase phase);
// A round avatar: coloured disc with initials (or a glyph when initials is empty).
// ring: draw a coloured status ring around it (0 = none).
void draw_avatar(Canvas &c, const ui::Palette &p, float cx, float cy, float radius, const std::string &name,
                 const std::string &initials, wchar_t glyph, uint32_t ring);

// Fluent icon glyphs (Segoe Fluent Icons on Windows 11, Segoe MDL2 Assets on 10).
namespace glyph {
constexpr wchar_t Video = 0xE714, Tv = 0xE7F4, Switch = 0xE8AB, Moon = 0xE708, Chat = 0xE8BD, Document = 0xE8A5,
                  Info = 0xE946, Lock = 0xE72E, Eye = 0xE7B3, Hide = 0xED1A, Play = 0xE768, Stop = 0xE71A,
                  ChevronDown = 0xE70D, Folder = 0xE8B7, Check = 0xE73E, Error = 0xE783, Warning = 0xE7BA,
                  Contact = 0xE77B, People = 0xE716, Permissions = 0xE8D7, Recent = 0xE823, Pause = 0xE769,
                  Volume = 0xE767, Picture = 0xE8B9, Color = 0xE790, Copy = 0xE8C8, Setting = 0xE713,
                  Sync = 0xE895, Message = 0xE8BD, Clock = 0xE916, Dial = 0xE75F, Tag = 0xE8EC, Ruler = 0xE8D4,
                  Zoom = 0xE71E, Stack = 0xE8FD, Mail = 0xE715, Speaker = 0xE7F5, Mute = 0xE74F,
                  Link = 0xE71B, Key = 0xE8D7, Accept = 0xE8FB, Cancel = 0xE711;
}

}  // namespace gfx

#endif
