#pragma once
#include <cstdint>
#include <map>
#include <mutex>

// Tracks a smoothed loudness (dBFS) per participant from 16-bit PCM chunks.
// Thread-safe: feed() is called from Zoom's audio thread, snapshot() from the main loop.
class AudioLevels {
public:
    // samples: interleaved int16, frames = samples per channel.
    void feed(uint32_t user_id, const int16_t *samples, size_t frames, int channels, int64_t now_ms);

    // Levels for everyone heard recently. Anyone not heard for stale_ms is dropped
    // (Zoom stops sending audio for muted people, so silence = no callbacks).
    std::map<uint32_t, double> snapshot(int64_t now_ms, int64_t stale_ms = 400);

    void clear();

    static double rms_db(const int16_t *samples, size_t count);

private:
    struct Entry {
        double db = -100.0;
        int64_t last_ms = 0;
    };
    std::mutex m_mtx;
    std::map<uint32_t, Entry> m_levels;
};
