#pragma once
// Turns chat messages into pop-up bubbles and sends them out: as their own
// transparent NDI source (CHAT=source) or drawn onto the speaker video
// (CHAT=overlay). Used by the Zoom bot and by --test-pattern (demo messages).
// No Zoom SDK code; call everything from one thread (the main loop).
#include "chat_overlay.h"
#include "config.h"
#include "ndi_sender.h"

#include <cstdint>
#include <string>

class ChatPresenter {
public:
    // chat_source: the second NDI sender for CHAT=source (nullptr otherwise).
    ChatPresenter(const Config &cfg, NdiSender &video, NdiSender *chat_source);
    ~ChatPresenter();

    bool enabled() const { return m_mode != ChatMode::Off; }

    // A new message (avatar may be empty: initials; phone = dial-in user).
    void add(const std::string &id, const std::string &name, const std::string &text, const BgraImage &avatar,
             bool phone, int64_t now_ms);
    bool edit(const std::string &id, const std::string &name, const std::string &text, const BgraImage &avatar,
              bool phone);
    bool remove(const std::string &id, int64_t now_ms);

    // Call every main-loop pass (~15 ms).
    void tick(int64_t now_ms);

private:
    BgraImage bubble(const std::string &name, const std::string &text, const BgraImage &avatar, bool phone);
    void output(int64_t now_ms);

    const Config &m_cfg;
    NdiSender &m_video;
    NdiSender *m_source;
    ChatMode m_mode;
    int m_w = 0, m_h = 0;          // output frame size
    ChatLayout m_layout;
    ChatFeed m_feed;

    uint64_t m_version = ~uint64_t{0};
    bool m_was_animating = false;
    int64_t m_next_ms = 0;          // frame pacing while animating (~30 fps)
    int64_t m_keepalive_ms = 0;     // CHAT=source: resend the frame every second
    int m_fit_w = 0, m_fit_h = 0;   // CHAT=overlay: speaker video size the overlay was made for
    BgraImage m_frame;              // CHAT=source: the full transparent frame
    int m_prev_x = 0, m_prev_y = 0, m_prev_w = 0, m_prev_h = 0;   // last sprite area in m_frame
    bool m_text_fail_logged = false;
};
