#pragma once
// Zoom chat pop-ups: each message becomes a bubble (avatar, name, text) that
// pops up in the bottom-left corner, stacks with the newer ones and fades out.
// The bubbles either go out as their own transparent NDI source (CHAT=source)
// or are drawn onto the speaker video (CHAT=overlay).
//
// Everything here is portable and unit-tested on the Mac, except
// render_text_block(), which uses GDI on Windows (returns false elsewhere).
#include "idle_frame.h"

#include <cstdint>
#include <string>
#include <vector>

// Bubble sizes for a w x h frame (all scale with the height). zoom = CHAT_ZOOM / 100:
// 1.5 makes everything 50 % bigger; bubbles are never wider than the frame.
struct ChatLayout {
    int margin = 0;       // gap to the frame edge
    int gap = 0;          // between stacked bubbles
    int width = 0;        // bubble width
    int pad = 0;          // inside the bubble
    int corner = 0;       // rounded-corner radius
    int avatar_r = 0;     // avatar circle radius
    int initials_px = 0;
    int name_px = 0;
    int text_px = 0;
    int line_gap = 0;     // between the name and the message
    int text_x = 0;       // left edge of the name / message inside the bubble
    int text_max_w = 0;   // wrap width of the message
    int max_lines = 4;    // longer messages end in "..."
};
ChatLayout chat_layout(int w, int h, double zoom = 1.0);

struct ChatBubbleParts {
    BgraImage avatar;     // profile picture (empty = initials)
    BgraImage initials;   // white text mask
    BgraImage name;       // white text mask (tinted with a light accent colour)
    BgraImage text;       // white text mask, already wrapped
    uint8_t accent[3] = {0xFF, 0x8C, 0x2D};   // B, G, R
};
// One bubble (layout.width wide, height to fit), straight alpha.
BgraImage make_chat_bubble(const ChatLayout &L, const ChatBubbleParts &parts);

// The messages on screen and their timing (fade in, hold, fade out).
class ChatFeed {
public:
    struct Settings {
        int show_ms = 12000;     // how long each message stays up
        int max_shown = 3;       // more than this: the oldest fades out early
        int fade_in_ms = 300;
        int fade_out_ms = 600;
    };
    struct Shown {
        const BgraImage *bubble;
        double opacity;   // 0..1
        double grow;      // 0..1: share of its height the bubble takes in the stack (animates the push-up)
    };

    ChatFeed() = default;
    explicit ChatFeed(Settings s) : m_s(s) {}
    void add(const std::string &id, BgraImage bubble, int64_t now_ms);
    bool replace(const std::string &id, BgraImage bubble);   // edited message
    bool remove(const std::string &id, int64_t now_ms);      // deleted message: fades out
    void clear() { m_items.clear(); ++m_version; }

    // Oldest first. Also drops fully faded messages.
    std::vector<Shown> visible(int64_t now_ms);
    bool animating(int64_t now_ms) const;   // something is fading / sliding right now
    bool empty() const { return m_items.empty(); }
    uint64_t version() const { return m_version; }   // bumps on add / replace / remove / expiry

private:
    struct Item {
        std::string id;
        BgraImage bubble;
        int64_t added_ms = 0;
        int64_t fade_from_ms = 0;   // fade-out start
    };
    Settings m_s;
    std::vector<Item> m_items;      // oldest first
    uint64_t m_version = 0;
};

// The bubble stack as one sprite, placed in the bottom-left corner of a w x h
// frame laid out with L. Empty sprite = nothing to show.
struct ChatSprite {
    int x = 0, y = 0;     // top-left in the frame (even numbers, for I420 chroma)
    BgraImage image;
};
ChatSprite compose_chat(int w, int h, const ChatLayout &L, const std::vector<ChatFeed::Shown> &shown);
// The same sprite resized for a frame of another size (keeps it in the corner).
ChatSprite fit_sprite(const ChatSprite &s, int from_w, int from_h, int to_w, int to_h);

// A sprite converted for drawing onto I420 video (Y/U/V with alpha).
struct YuvSprite {
    int x = 0, y = 0, w = 0, h = 0;          // even
    std::vector<uint8_t> y_plane, a, u, v, ca;   // ca = chroma alpha (w/2 x h/2)
    bool empty() const { return w <= 0 || h <= 0; }
};
YuvSprite to_yuv_sprite(const ChatSprite &s, bool bt709);

// What NdiSender draws on its frames: one sprite per frame size.
struct OverlayLayer {
    int frame_w = 0, frame_h = 0;
    ChatSprite bgra;
    YuvSprite yuv;
};

// Draw onto a w x h I420 frame (planes packed: strides w, w/2, w/2).
void blend_i420(uint8_t *y, uint8_t *u, uint8_t *v, int w, int h, const YuvSprite &s);
// Draw onto a w x h BGRA frame (straight alpha), stride = bytes per row.
void blend_bgra(uint8_t *bgra, int w, int h, int stride, const ChatSprite &s);

// Collapse a chat message for one log line: newlines -> spaces, cut at max_chars code points.
std::string chat_log_text(const std::string &utf8, size_t max_chars = 200);

// Draw wrapped, left-aligned white text (alpha = coverage) in Segoe UI at about
// px pixels: lines break at spaces (long words are split) and on newlines, at
// most max_lines lines; anything left over ends the last line with "...".
// Windows only (GDI); returns false elsewhere or on error.
bool render_text_block(const std::string &utf8, int px, int max_w, int max_lines, BgraImage &out);
