#include "chat_presenter.h"
#include "log.h"
#include "speaker_card.h"

#include <algorithm>
#include <cstring>
#include <memory>

namespace {
ChatFeed::Settings feed_settings(const Config &cfg)
{
    ChatFeed::Settings s;
    s.show_ms = cfg.chat_show_ms;
    s.max_shown = cfg.chat_max;
    return s;
}
} // namespace

ChatPresenter::ChatPresenter(const Config &cfg, NdiSender &video, NdiSender *chat_source)
    : m_cfg(cfg), m_video(video), m_source(chat_source), m_mode(cfg.chat_mode), m_feed(feed_settings(cfg))
{
    if (m_mode == ChatMode::Source && !m_source) m_mode = ChatMode::Off;   // the chat NDI source didn't open
    output_size(cfg.resolution, m_w, m_h);
    m_layout = chat_layout(m_w, m_h, cfg.chat_zoom / 100.0);
    if (m_mode == ChatMode::Overlay) m_video.keep_last_frame(true);   // for resend_last()
}

ChatPresenter::~ChatPresenter()
{
    if (m_mode == ChatMode::Overlay) m_video.set_overlay(nullptr);
}

BgraImage ChatPresenter::bubble(const std::string &name, const std::string &text, const BgraImage &avatar, bool phone)
{
    const ChatLayout &L = m_layout;
    ChatBubbleParts p;
    accent_for(name, p.accent);
    p.avatar = avatar;
    bool ok = render_text(name, L.name_px, L.text_max_w, true, p.name);
    if (p.avatar.empty()) {
        const std::string ini = phone ? std::string(kPhoneGlyph) : name_initials(name);
        ok = render_text(ini, L.initials_px, 2 * L.avatar_r, true, p.initials, ini == kPhoneGlyph) && ok;
    }
    ok = render_text_block(text, L.text_px, L.text_max_w, L.max_lines, p.text) && ok;
    if (!ok && !m_text_fail_logged) {
        m_text_fail_logged = true;
        logx::warn("Could not draw the chat text.");
    }
    return make_chat_bubble(L, p);
}

void ChatPresenter::add(const std::string &id, const std::string &name, const std::string &text,
                        const BgraImage &avatar, bool phone, int64_t now_ms)
{
    if (!enabled()) return;
    m_feed.add(id, bubble(name, text, avatar, phone), now_ms);
}

bool ChatPresenter::edit(const std::string &id, const std::string &name, const std::string &text,
                         const BgraImage &avatar, bool phone)
{
    if (!enabled()) return false;
    return m_feed.replace(id, bubble(name, text, avatar, phone));
}

bool ChatPresenter::remove(const std::string &id, int64_t now_ms)
{
    return enabled() && m_feed.remove(id, now_ms);
}

void ChatPresenter::tick(int64_t now_ms)
{
    if (enabled()) output(now_ms);
}

void ChatPresenter::output(int64_t now_ms)
{
    const auto shown = m_feed.visible(now_ms);
    const bool anim = m_feed.animating(now_ms);
    bool changed = m_feed.version() != m_version || anim || m_was_animating;

    if (m_mode == ChatMode::Source) {
        if (!(changed && now_ms >= m_next_ms) && now_ms < m_keepalive_ms) return;
        if (m_frame.empty()) {
            m_frame.width = m_w;
            m_frame.height = m_h;
            m_frame.pixels.assign(static_cast<size_t>(m_w) * m_h * 4, 0);   // fully transparent
        }
        if (changed) {
            for (int y = m_prev_y; y < m_prev_y + m_prev_h; ++y)   // clear the old bubbles
                std::memset(&m_frame.pixels[(static_cast<size_t>(y) * m_w + m_prev_x) * 4], 0,
                            static_cast<size_t>(m_prev_w) * 4);
            const ChatSprite s = compose_chat(m_w, m_h, m_layout, shown);
            const int sw = std::min(s.image.width, m_w - s.x), sh = std::min(s.image.height, m_h - s.y);
            for (int y = 0; y < sh; ++y)
                std::memcpy(&m_frame.pixels[(static_cast<size_t>(s.y + y) * m_w + s.x) * 4],
                            &s.image.pixels[static_cast<size_t>(y) * s.image.width * 4], static_cast<size_t>(sw) * 4);
            m_prev_x = s.x;
            m_prev_y = s.y;
            m_prev_w = std::max(0, sw);
            m_prev_h = std::max(0, sh);
            m_version = m_feed.version();
            m_was_animating = anim;
            m_next_ms = now_ms + 33;
        }
        m_source->send_bgra(m_w, m_h, m_frame.pixels.data(), m_w * 4);
        m_keepalive_ms = now_ms + 1000;
        return;
    }

    // CHAT=overlay: one layer at the output size (cards, idle frames, most video)
    // and one fitted to the speaker's video size when that differs.
    // (Only while speaker video is actually coming at that size.)
    const bool video = m_video.ms_since_i420() < 2000;
    const int vw = video ? m_video.last_i420_width() : 0, vh = video ? m_video.last_i420_height() : 0;
    if (vw != m_fit_w || vh != m_fit_h) changed = true;
    if (!changed || now_ms < m_next_ms) return;
    m_fit_w = vw;
    m_fit_h = vh;
    const bool bt709 = m_cfg.resolution >= 720;   // matches the colour space asked from Zoom
    const ChatSprite s = compose_chat(m_w, m_h, m_layout, shown);
    if (s.image.empty()) {
        m_video.set_overlay(nullptr);
    } else {
        auto layers = std::make_shared<std::vector<OverlayLayer>>();
        OverlayLayer base;
        base.frame_w = m_w;
        base.frame_h = m_h;
        base.bgra = s;
        base.yuv = to_yuv_sprite(s, bt709);
        layers->push_back(std::move(base));
        if (vw > 0 && vh > 0 && (vw != m_w || vh != m_h)) {
            OverlayLayer fit;
            fit.frame_w = vw;
            fit.frame_h = vh;
            fit.bgra = fit_sprite(s, m_w, m_h, vw, vh);
            fit.yuv = to_yuv_sprite(fit.bgra, bt709);
            layers->push_back(std::move(fit));
        }
        m_video.set_overlay(std::move(layers));
    }
    m_version = m_feed.version();
    m_was_animating = anim;
    m_next_ms = now_ms + 40;   // ~25 fps while bubbles move
    // No live video right now (camera-off card, idle picture, hold): resend the
    // last frame so the bubbles still appear, move and disappear.
    m_video.resend_if_idle();
}
