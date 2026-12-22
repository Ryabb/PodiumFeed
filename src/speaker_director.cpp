#include "speaker_director.h"
#include <algorithm>

uint32_t SpeakerDirector::update(const std::map<uint32_t, double> &levels,
                                 const std::function<bool(uint32_t)> &eligible, int64_t now_ms)
{
    // 1. Loudest eligible person above the threshold.
    uint32_t loudest = 0;
    double loudest_db = m_s.silence_db;
    for (const auto &[id, db] : levels) {
        if (db > loudest_db && eligible(id)) {
            loudest = id;
            loudest_db = db;
        }
    }

    // 2. Current speaker gone (left / camera off): cut immediately.
    if (m_current != 0 && !eligible(m_current)) {
        m_current = loudest;
        m_current_since = now_ms;
        m_candidate = 0;
        return m_current;
    }

    // 3. Nobody on screen yet: take the first person who talks.
    if (m_current == 0) {
        if (loudest != 0) {
            m_current = loudest;
            m_current_since = now_ms;
            m_last_voice_ms = now_ms;
        }
        m_candidate = 0;
        return m_current;
    }

    // 4. Silence or the current speaker is loudest: stay (or go idle after a long silence).
    if (loudest == 0 || loudest == m_current) {
        m_candidate = 0;
        if (loudest != 0) m_last_voice_ms = now_ms;
        else if (m_s.idle_after_ms > 0 && now_ms - std::max(m_last_voice_ms, m_current_since) >= m_s.idle_after_ms)
            m_current = 0;
        return m_current;
    }
    m_last_voice_ms = now_ms;

    // 5. Someone else is loudest: start / continue their timer.
    if (loudest != m_candidate) {
        m_candidate = loudest;
        m_candidate_since = now_ms;
    }
    const bool candidate_ready = now_ms - m_candidate_since >= m_s.switch_delay_ms;
    const bool hold_done = now_ms - m_current_since >= m_s.min_hold_ms;
    if (candidate_ready && hold_done) {
        m_current = m_candidate;
        m_current_since = now_ms;
        m_candidate = 0;
    }
    return m_current;
}
