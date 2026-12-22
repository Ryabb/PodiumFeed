#pragma once
#include "chat_overlay.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct NDIlib_v6_3;

// Sends one NDI source (video + optional audio). Loads the NDI Runtime at
// run time (installed separately, as DistroAV also requires), so no NDI
// files need to ship with the app. Video and audio may be sent from different
// threads; close() waits for any send in progress.
class NdiSender {
public:
    ~NdiSender();

    bool open(const std::string &source_name, std::string &error);
    void close();
    bool is_open() const { return m_open.load(); }

    // I420 planes with their strides (bytes per row). full_range = the input is
    // 0-255 (JPEG range); it is converted to the 16-235 video range NDI expects.
    void send_i420(int width, int height, const uint8_t *y, int y_stride, const uint8_t *u,
                   int u_stride, const uint8_t *v, int v_stride, bool full_range = false);
    // Solid black frame (used before the first speaker / when nobody has video).
    void send_black(int width, int height);
    // BGRA frame with alpha (idle image / transparent). stride = bytes per row.
    void send_bgra(int width, int height, const uint8_t *bgra, int stride);
    // While blocked, send_i420 drops frames (checked under the video lock, so no
    // frame that arrives after block_i420(true) returns can go out).
    void block_i420(bool blocked);
    // Interleaved 16-bit PCM. frames = samples per channel.
    void send_audio_s16(const int16_t *pcm, int frames, int channels, int sample_rate);

    int connections();                 // how many receivers (e.g. OBS) are watching
    int last_width() const { return m_last_w.load(); }
    int last_height() const { return m_last_h.load(); }
    int last_i420_width() const { return m_i420_w.load(); }
    int last_i420_height() const { return m_i420_h.load(); }

    // Drawn on top of every frame whose size matches one of the layers (CHAT=overlay).
    // nullptr = none. Safe to call from any thread.
    using Overlay = std::shared_ptr<const std::vector<OverlayLayer>>;
    void set_overlay(Overlay layers);
    // Send the last frame again with the current overlay (when no new video is
    // coming but the overlay changed). False if there is nothing to resend.
    bool resend_last();
    // resend_last() only when no new video is flowing: the last frame was a
    // still picture (BGRA card / idle) or no new I420 frame came for 150 ms.
    bool resend_if_idle();
    // Keep a copy of every BGRA frame for resend_last() (the main feed with CHAT=overlay).
    void keep_last_frame(bool keep);
    // Milliseconds since a new frame (not a resend) went out; large if never.
    int64_t ms_since_new_frame() const;
    int64_t ms_since_i420() const;     // since the last new I420 (speaker video) frame

private:
    Overlay overlay();
    const OverlayLayer *layer_for(const Overlay &ov, int w, int h) const;
    void send_i420_locked(int w, int h, const Overlay &ov);
    void send_bgra_locked(int w, int h, const uint8_t *bgra, int stride, const Overlay &ov);

    void *m_lib = nullptr;
    const NDIlib_v6_3 *m_ndi = nullptr;
    void *m_send = nullptr;
    std::atomic<bool> m_open{false};
    std::mutex m_video_mtx, m_audio_mtx;
    std::vector<uint8_t> m_frame;
    bool m_i420_blocked = false;       // guarded by m_video_mtx
    std::atomic<int> m_last_w{0}, m_last_h{0}, m_i420_w{0}, m_i420_h{0};
    // Last frame as received (before the overlay), for resend_last(). Guarded by m_video_mtx.
    int m_kind = 0;                    // 0 none, 1 I420 (in m_frame), 2 BGRA (in m_last_bgra)
    int m_kind_w = 0, m_kind_h = 0;
    std::vector<uint8_t> m_last_bgra, m_out;
    bool m_keep_last = false;          // guarded by m_video_mtx
    std::mutex m_overlay_mtx;
    Overlay m_overlay;
    std::atomic<int64_t> m_new_frame_ms{0}, m_i420_ms{0};
};
