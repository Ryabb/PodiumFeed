#pragma once
// "Camera off" card: what the feed shows while someone talks with their camera
// off. Their Zoom profile picture in a circle with their name under it, or (no
// picture) a coloured circle with their initials, like Zoom's own tiles.
//
// The layout and pixel work are portable (unit-tested on the Mac). Text is
// drawn by render_text(), which uses GDI on Windows; elsewhere it returns false
// and the card is built without text.
#include "idle_frame.h"

#include <cstdint>
#include <string>

struct CardLayout {
    int cx = 0, cy = 0, radius = 0;   // picture circle
    int name_top = 0;                 // top edge of the name text
    int name_px = 0;                  // name font size (pixels)
    int name_max_w = 0;               // longer names are cut with "..."
    int initials_px = 0;              // initials font size (pixels)
};
CardLayout card_layout(int w, int h);

struct CardParts {
    BgraImage avatar;       // profile picture (any size; centre-cropped to a circle). Empty = initials.
    BgraImage initials;     // white text with alpha, from render_text()
    BgraImage name;         // white text with alpha, from render_text()
    uint8_t accent[3] = {0xFF, 0x8C, 0x2D};   // B, G, R of the initials circle (Zoom blue)
};

// Build the w x h opaque card.
BgraImage make_speaker_card(int w, int h, const CardParts &parts);

// Shared drawing helpers (also used by the chat bubbles). All work on
// transparent images too (straight alpha).
// Paint colour bgr over one BGRA pixel with coverage a (0..1).
void over_pixel(uint8_t *bgra, const uint8_t bgr[3], double a);
// Paint a text mask (alpha = coverage, e.g. from render_text) at (x0, y0) in colour bgr.
void blend_mask(BgraImage &dst, const BgraImage &mask, int x0, int y0, const uint8_t bgr[3], double opacity = 1.0);
// Anti-aliased round avatar at (cx, cy): the picture "cover"-cropped into the
// circle, or (no picture) the accent colour with the initials mask centred on its ink.
void draw_avatar_disc(BgraImage &dst, int cx, int cy, int radius, const BgraImage &avatar, const uint8_t accent[3],
                      const BgraImage &initials);

// "Alex Morgan" -> "AM", "cher" -> "C", "Alex Morgan (he/him)" -> "AM",
// "Alex Morgan | Acme" -> "AM". Words that don't start with a letter or digit
// (symbols, emoji, quotes) are skipped; "(", "[", "|" and a lone dash end the
// name. UTF-8 safe; ASCII is upper-cased. Empty / nothing usable -> "?".
// A name with digits but no letters (a phone dial-in) gives kPhoneGlyph.
std::string name_initials(const std::string &utf8_name);
constexpr const char *kPhoneGlyph = "\xE2\x98\x8E";   // U+260E telephone

// A stable colour (B, G, R) for a name, from a small Zoom-like palette.
void accent_for(const std::string &utf8_name, uint8_t bgr[3]);

// Draw one line of white text (alpha = coverage) at about px pixels tall, in
// Segoe UI (symbol = Segoe UI Symbol, for kPhoneGlyph). Lines wider than max_w
// are cut with "...". Windows only (GDI); returns false elsewhere or on error.
bool render_text(const std::string &utf8, int px, int max_w, bool bold, BgraImage &out, bool symbol = false);
