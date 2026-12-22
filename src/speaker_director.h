#pragma once
#include <cstdint>
#include <functional>
#include <map>

// Decides which participant is "the active speaker" from per-person audio levels.
// Pure logic (no Zoom calls) so it can be unit-tested anywhere.
//
// Rules:
//  * The candidate is the loudest eligible person above the silence threshold.
//  * We cut to a new candidate only after they've been the loudest for
//    switch_delay_ms, AND the current speaker has been on screen for min_hold_ms.
//  * If the current speaker becomes ineligible (left, camera off), we cut to the
//    candidate right away (or clear to 0 if nobody is talking).
//  * Silence keeps the current speaker on screen, unless idle_after_ms > 0:
//    then after that much silence we clear to 0 (the app shows its idle frame)
//    and cut straight to the next person who talks.
class SpeakerDirector {
public:
    struct Settings {
        int switch_delay_ms = 600;
        int min_hold_ms = 2000;
        double silence_db = -45.0;
        int idle_after_ms = 0;   // 0 = never go idle on silence
    };

    explicit SpeakerDirector(Settings s) : m_s(s) {}

    // levels: user id -> current level in dBFS. eligible(id) says whether that
    // person can be shown (in meeting, camera on, not the bot itself).
    // Returns the user id to show (0 = nobody yet).
    uint32_t update(const std::map<uint32_t, double> &levels,
                    const std::function<bool(uint32_t)> &eligible, int64_t now_ms);

    uint32_t current() const { return m_current; }
    void reset() { m_current = 0; m_candidate = 0; m_current_since = m_candidate_since = m_last_voice_ms = 0; }

private:
    Settings m_s;
    uint32_t m_current = 0;
    int64_t m_current_since = 0;
    uint32_t m_candidate = 0;
    int64_t m_candidate_since = 0;
    int64_t m_last_voice_ms = 0;
};
