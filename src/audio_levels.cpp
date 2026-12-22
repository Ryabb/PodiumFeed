#include "audio_levels.h"
#include <algorithm>
#include <cmath>

double AudioLevels::rms_db(const int16_t *samples, size_t count)
{
    if (!samples || count == 0) return -100.0;
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double s = samples[i] / 32768.0;
        sum += s * s;
    }
    const double rms = std::sqrt(sum / static_cast<double>(count));
    return rms <= 1e-5 ? -100.0 : 20.0 * std::log10(rms);
}

void AudioLevels::feed(uint32_t user_id, const int16_t *samples, size_t frames, int channels,
                       int64_t now_ms)
{
    if (user_id == 0 || channels <= 0) return;
    const double db = rms_db(samples, frames * static_cast<size_t>(channels));
    std::lock_guard<std::mutex> lk(m_mtx);
    Entry &e = m_levels[user_id];
    // Fast attack, slower release so a breath between words doesn't drop someone.
    if (e.last_ms == 0 || db > e.db) e.db = db;
    else e.db = e.db * 0.85 + db * 0.15;
    e.last_ms = now_ms;
}

std::map<uint32_t, double> AudioLevels::snapshot(int64_t now_ms, int64_t stale_ms)
{
    std::map<uint32_t, double> out;
    std::lock_guard<std::mutex> lk(m_mtx);
    for (auto it = m_levels.begin(); it != m_levels.end();) {
        if (now_ms - it->second.last_ms > stale_ms) {
            it = m_levels.erase(it);
        } else {
            out[it->first] = it->second.db;
            ++it;
        }
    }
    return out;
}

void AudioLevels::clear()
{
    std::lock_guard<std::mutex> lk(m_mtx);
    m_levels.clear();
}
