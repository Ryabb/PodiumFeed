#include "idle_frame.h"
#include "platform.h"

#include <algorithm>
#include <cmath>

void output_size(int resolution, int &w, int &h)
{
    if (resolution == 1080) { w = 1920; h = 1080; }
    else if (resolution == 360) { w = 640; h = 360; }
    else { w = 1280; h = 720; }
}

// Bilinear sample of src at (fx, fy) in source pixel coordinates.
void sample_bgra(const BgraImage &src, double fx, double fy, uint8_t out[4])
{
    fx = std::clamp(fx, 0.0, static_cast<double>(src.width - 1));
    fy = std::clamp(fy, 0.0, static_cast<double>(src.height - 1));
    const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
    const int x1 = std::min(x0 + 1, src.width - 1), y1 = std::min(y0 + 1, src.height - 1);
    const double ax = fx - x0, ay = fy - y0;
    const auto px = [&](int x, int y) { return &src.pixels[(static_cast<size_t>(y) * src.width + x) * 4]; };
    const uint8_t *p00 = px(x0, y0), *p10 = px(x1, y0), *p01 = px(x0, y1), *p11 = px(x1, y1);
    // Weight colour by alpha so transparent pixels don't bleed dark edges.
    double a = 0, c[3] = {0, 0, 0};
    const double w[4] = {(1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay};
    const uint8_t *p[4] = {p00, p10, p01, p11};
    for (int i = 0; i < 4; ++i) {
        const double pa = p[i][3] / 255.0 * w[i];
        a += pa;
        for (int k = 0; k < 3; ++k) c[k] += p[i][k] * pa;
    }
    for (int k = 0; k < 3; ++k) out[k] = static_cast<uint8_t>(a > 0 ? std::lround(c[k] / a) : 0);
    out[3] = static_cast<uint8_t>(std::lround(a * 255.0));
}

BgraImage make_idle_frame(IdleMode mode, int w, int h, const BgraImage &src)
{
    BgraImage f;
    f.width = w;
    f.height = h;
    f.pixels.assign(static_cast<size_t>(w) * h * 4, 0);   // fully transparent
    if (mode == IdleMode::Transparent || mode == IdleMode::Hold) return f;

    if (mode == IdleMode::Black || src.empty()) {
        for (size_t i = 3; i < f.pixels.size(); i += 4) f.pixels[i] = 255;   // opaque black
        return f;
    }

    // Image: fit inside w x h, keep aspect, centre.
    const double scale = std::min(static_cast<double>(w) / src.width, static_cast<double>(h) / src.height);
    const int dw = std::max(1, static_cast<int>(std::lround(src.width * scale)));
    const int dh = std::max(1, static_cast<int>(std::lround(src.height * scale)));
    const int ox = (w - dw) / 2, oy = (h - dh) / 2;
    for (int y = 0; y < dh; ++y) {
        const double fy = (y + 0.5) / scale - 0.5;
        uint8_t *row = &f.pixels[(static_cast<size_t>(oy + y) * w + ox) * 4];
        for (int x = 0; x < dw; ++x) sample_bgra(src, (x + 0.5) / scale - 0.5, fy, row + x * 4);
    }
    return f;
}

#if defined(ZSN_WIN) && !defined(ZSN_FAKE_WIN32)
#include <windows.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace {
template <class T> struct ComPtr {
    T *p = nullptr;
    ~ComPtr() { if (p) p->Release(); }
    T **operator&() { return &p; }
    T *operator->() { return p; }
};
std::wstring widen(const std::string &s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}
} // namespace

bool load_image(const std::string &path, BgraImage &out, std::string &error)
{
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = SUCCEEDED(co);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        UINT w = 0, h = 0;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr))
            hr = factory->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&conv);
        if (SUCCEEDED(hr))
            hr = conv->Initialize(frame.p, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
                                  0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) hr = conv->GetSize(&w, &h);
        if (SUCCEEDED(hr) && (w == 0 || h == 0 || w > 16384 || h > 16384)) hr = E_FAIL;
        if (SUCCEEDED(hr)) {
            out.width = static_cast<int>(w);
            out.height = static_cast<int>(h);
            out.pixels.resize(static_cast<size_t>(w) * h * 4);
            hr = conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.pixels.size()), out.pixels.data());
        }
        if (SUCCEEDED(hr)) ok = true;
        else {
            char buf[16];
            snprintf(buf, sizeof buf, "0x%08lX", static_cast<unsigned long>(hr));
            error = "Could not read image " + path + " (" + buf + ")";
            out = BgraImage{};
        }
    }
    if (uninit) CoUninitialize();
    return ok;
}
#else
bool load_image(const std::string &path, BgraImage &out, std::string &error)
{
    out = BgraImage{};
    error = "Loading images is only supported on Windows (" + path + ")";
    return false;
}
#endif
