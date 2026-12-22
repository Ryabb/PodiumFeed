#pragma once
#include <cstdint>
#include <vector>

// Colour bars with a moving box, as I420 (BT.709 limited range), for testing
// the NDI path without Zoom.
struct I420Image {
    int width = 0, height = 0;
    std::vector<uint8_t> y, u, v;
};

void render_test_pattern(I420Image &img, int width, int height, int frame_no);

// 1 kHz tone, interleaved stereo int16, at -20 dBFS. Phase carries over between calls.
void render_tone(std::vector<int16_t> &pcm, int frames, int sample_rate, double &phase);
