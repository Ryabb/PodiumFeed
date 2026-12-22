#include "test_pattern.h"
#include <cmath>

namespace {
struct Yuv { uint8_t y, u, v; };

// 75% SMPTE-style bars in BT.709 limited range.
const Yuv kBars[7] = {
    {180, 128, 128},  // white
    {168, 44, 136},   // yellow
    {145, 147, 44},   // cyan
    {133, 63, 52},    // green
    {63, 193, 204},   // magenta
    {51, 109, 212},   // red
    {28, 212, 120},   // blue
};
} // namespace

void render_test_pattern(I420Image &img, int w, int h, int frame_no)
{
    img.width = w;
    img.height = h;
    img.y.assign(static_cast<size_t>(w) * h, 16);
    img.u.assign(static_cast<size_t>(w / 2) * (h / 2), 128);
    img.v.assign(static_cast<size_t>(w / 2) * (h / 2), 128);

    for (int r = 0; r < h; ++r) {
        for (int c = 0; c < w; ++c) {
            const Yuv &b = kBars[c * 7 / w];
            img.y[static_cast<size_t>(r) * w + c] = b.y;
            if ((r & 1) == 0 && (c & 1) == 0) {
                const size_t ci = static_cast<size_t>(r / 2) * (w / 2) + c / 2;
                img.u[ci] = b.u;
                img.v[ci] = b.v;
            }
        }
    }

    // Moving black box so a frozen feed is obvious.
    const int box = h / 6;
    const int span = w - box;
    const int pos = span > 0 ? (frame_no * 8) % (2 * span) : 0;
    const int x0 = pos < span ? pos : 2 * span - pos;
    const int y0 = h - box - h / 12;
    for (int r = y0; r < y0 + box && r < h; ++r)
        for (int c = x0; c < x0 + box && c < w; ++c) {
            img.y[static_cast<size_t>(r) * w + c] = 16;
            if ((r & 1) == 0 && (c & 1) == 0) {
                const size_t ci = static_cast<size_t>(r / 2) * (w / 2) + c / 2;
                img.u[ci] = 128;
                img.v[ci] = 128;
            }
        }
}

void render_tone(std::vector<int16_t> &pcm, int frames, int sample_rate, double &phase)
{
    pcm.resize(static_cast<size_t>(frames) * 2);
    const double step = 2.0 * 3.14159265358979323846 * 1000.0 / sample_rate;
    const double amp = 32767.0 * 0.1;  // -20 dBFS
    for (int i = 0; i < frames; ++i) {
        const auto s = static_cast<int16_t>(std::lround(std::sin(phase) * amp));
        pcm[static_cast<size_t>(i) * 2] = s;
        pcm[static_cast<size_t>(i) * 2 + 1] = s;
        phase += step;
        if (phase > 2.0 * 3.14159265358979323846) phase -= 2.0 * 3.14159265358979323846;
    }
}
