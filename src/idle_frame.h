#pragma once
#include <cstdint>
#include <string>
#include <vector>

// What the feed shows when nobody is talking (or nobody can be shown).
enum class IdleMode { Hold, Black, Transparent, Image };

// A BGRA picture (4 bytes per pixel, rows packed, alpha straight, 255 = opaque).
struct BgraImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
    bool empty() const { return width <= 0 || height <= 0 || pixels.empty(); }
};

// Output size for RESOLUTION (360 / 720 / 1080), always 16:9.
void output_size(int resolution, int &w, int &h);

// Build the idle frame at w x h. For Image, `src` is scaled to fit (keeping its
// shape) and centred; the bars around it are transparent. If `src` is empty in
// Image mode, falls back to black.
BgraImage make_idle_frame(IdleMode mode, int w, int h, const BgraImage &src);

// Bilinear sample of src at (fx, fy) in source pixel coordinates (edges clamped).
// Colour is alpha-weighted so transparent pixels don't bleed dark fringes.
void sample_bgra(const BgraImage &src, double fx, double fy, uint8_t out[4]);

// Load a PNG/JPG/BMP/GIF/TIFF into BGRA (Windows: uses WIC). Returns false with
// an error message if the file can't be read. Not available on other OSes.
bool load_image(const std::string &path, BgraImage &out, std::string &error);
