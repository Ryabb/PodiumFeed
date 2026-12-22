#include "ndi_sender.h"
#include "platform.h"
#include "log.h"
#include <Processing.NDI.Lib.h>
#include <array>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(ZSN_WIN)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
using LoadFn = const NDIlib_v6_3 *(*)(void);

void *load_library(std::string &tried)
{
    std::vector<std::string> candidates;
    if (const char *dir = std::getenv(NDILIB_REDIST_FOLDER)) {
        std::string d = dir;
        if (!d.empty() && d.back() != '/' && d.back() != '\\') d += "/";
        candidates.push_back(d + NDILIB_LIBRARY_NAME);
    }
    candidates.push_back(NDILIB_LIBRARY_NAME);   // next to the exe / on PATH
#if defined(__APPLE__)
    candidates.push_back("/usr/local/lib/libndi.dylib");
#endif
    for (const auto &path : candidates) {
        tried += "  " + path + "\n";
#if defined(ZSN_WIN)
        if (HMODULE h = LoadLibraryA(path.c_str())) return h;
#else
        if (void *h = dlopen(path.c_str(), RTLD_LOCAL | RTLD_LAZY)) return h;
#endif
    }
    return nullptr;
}

void *find_symbol(void *lib, const char *name)
{
#if defined(ZSN_WIN)
    return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

void free_library(void *lib)
{
#if defined(ZSN_WIN)
    FreeLibrary(static_cast<HMODULE>(lib));
#else
    dlclose(lib);
#endif
}

int64_t steady_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Full range (0-255) -> video range: Y 16-235, U/V 16-240.
struct RangeLut {
    std::array<uint8_t, 256> y{}, c{};
    RangeLut()
    {
        for (int i = 0; i < 256; ++i) {
            y[i] = static_cast<uint8_t>(16 + (i * 219 + 127) / 255);
            c[i] = static_cast<uint8_t>(16 + (i * 224 + 127) / 255);
        }
    }
};
const RangeLut &lut()
{
    static const RangeLut l;
    return l;
}

void copy_plane(uint8_t *dst, int dst_w, const uint8_t *src, int src_stride, int rows,
                const std::array<uint8_t, 256> *map)
{
    for (int r = 0; r < rows; ++r) {
        uint8_t *d = dst + static_cast<size_t>(r) * dst_w;
        const uint8_t *s = src + static_cast<size_t>(r) * src_stride;
        if (map)
            for (int i = 0; i < dst_w; ++i) d[i] = (*map)[s[i]];
        else
            std::memcpy(d, s, static_cast<size_t>(dst_w));
    }
}
} // namespace

NdiSender::~NdiSender() { close(); }

bool NdiSender::open(const std::string &source_name, std::string &error)
{
    std::string tried;
    m_lib = load_library(tried);
    if (!m_lib) {
        error = "NDI runtime not found. Install the NDI Runtime 6.3+ from https://ndi.video/tools/. Tried:\n" + tried;
        return false;
    }
    auto load = reinterpret_cast<LoadFn>(find_symbol(m_lib, "NDIlib_v6_load"));
    if (!load) load = reinterpret_cast<LoadFn>(find_symbol(m_lib, "NDIlib_v5_load"));
    m_ndi = load ? load() : nullptr;
    if (!m_ndi) {
        error = "The NDI runtime is too old. Install NDI Runtime 6.3 or newer.";
        close();
        return false;
    }
    if (!m_ndi->initialize()) {
        error = "NDI failed to start (this CPU may not be supported).";
        close();
        return false;
    }
    NDIlib_send_create_t create{};
    create.p_ndi_name = source_name.c_str();
    create.p_groups = nullptr;
    create.clock_video = false;   // send frames as Zoom delivers them
    create.clock_audio = false;
    m_send = m_ndi->send_create(&create);
    if (!m_send) {
        error = "Could not create the NDI source \"" + source_name + "\".";
        close();
        return false;
    }
    m_open = true;
    return true;
}

void NdiSender::close()
{
    m_open = false;
    std::lock_guard<std::mutex> lv(m_video_mtx);   // wait for sends in progress
    std::lock_guard<std::mutex> la(m_audio_mtx);
    if (m_ndi && m_send) m_ndi->send_destroy(static_cast<NDIlib_send_instance_t>(m_send));
    m_send = nullptr;
    if (m_ndi) m_ndi->destroy();
    m_ndi = nullptr;
    if (m_lib) free_library(m_lib);
    m_lib = nullptr;
}

void NdiSender::set_overlay(Overlay layers)
{
    std::lock_guard<std::mutex> lk(m_overlay_mtx);
    m_overlay = std::move(layers);
}

NdiSender::Overlay NdiSender::overlay()
{
    std::lock_guard<std::mutex> lo(m_overlay_mtx);
    return m_overlay;
}

void NdiSender::keep_last_frame(bool keep)
{
    std::lock_guard<std::mutex> lk(m_video_mtx);
    m_keep_last = keep;
    if (!keep) {
        if (m_kind == 2) m_kind = 0;
        std::vector<uint8_t>().swap(m_last_bgra);
    }
}

const OverlayLayer *NdiSender::layer_for(const Overlay &ov, int w, int h) const
{
    if (!ov) return nullptr;
    for (const OverlayLayer &l : *ov)
        if (l.frame_w == w && l.frame_h == h) return &l;
    return nullptr;
}

int64_t NdiSender::ms_since_new_frame() const
{
    const int64_t t = m_new_frame_ms.load();
    return t == 0 ? (int64_t{1} << 40) : steady_ms() - t;
}

int64_t NdiSender::ms_since_i420() const
{
    const int64_t t = m_i420_ms.load();
    return t == 0 ? (int64_t{1} << 40) : steady_ms() - t;
}

void NdiSender::send_i420(int w, int h, const uint8_t *y, int ys, const uint8_t *u, int us,
                          const uint8_t *v, int vs, bool full_range)
{
    if (!m_open || w <= 0 || h <= 0 || (w & 1) || (h & 1) || !y || !u || !v) return;
    std::lock_guard<std::mutex> lk(m_video_mtx);
    const Overlay ov = overlay();   // lock order: video, then overlay
    if (!m_send || m_i420_blocked) return;
    const size_t y_len = static_cast<size_t>(w) * h;
    const int cw = w / 2, ch = h / 2;
    m_frame.resize(y_len + 2 * static_cast<size_t>(cw) * ch);
    uint8_t *dy = m_frame.data();
    uint8_t *du = dy + y_len;
    uint8_t *dv = du + static_cast<size_t>(cw) * ch;
    copy_plane(dy, w, y, ys, h, full_range ? &lut().y : nullptr);
    copy_plane(du, cw, u, us, ch, full_range ? &lut().c : nullptr);
    copy_plane(dv, cw, v, vs, ch, full_range ? &lut().c : nullptr);
    m_kind = 1;
    m_kind_w = w;
    m_kind_h = h;
    m_i420_w = w;
    m_i420_h = h;
    m_new_frame_ms = steady_ms();
    m_i420_ms = m_new_frame_ms.load();
    send_i420_locked(w, h, ov);
}

// m_frame holds a packed w x h I420 frame; the overlay goes onto a copy so
// m_frame stays clean for resend_last().
void NdiSender::send_i420_locked(int w, int h, const Overlay &ov)
{
    const uint8_t *data = m_frame.data();
    const OverlayLayer *layer = layer_for(ov, w, h);
    if (layer && !layer->yuv.empty()) {
        m_out.assign(m_frame.begin(), m_frame.end());
        uint8_t *oy = m_out.data();
        uint8_t *ou = oy + static_cast<size_t>(w) * h;
        uint8_t *ovp = ou + static_cast<size_t>(w / 2) * (h / 2);
        blend_i420(oy, ou, ovp, w, h, layer->yuv);
        data = m_out.data();
    }
    NDIlib_video_frame_v2_t f{};
    f.xres = w;
    f.yres = h;
    f.FourCC = NDIlib_FourCC_video_type_I420;
    f.frame_rate_N = 30000;
    f.frame_rate_D = 1001;
    f.picture_aspect_ratio = 0.0f;   // square pixels
    f.frame_format_type = NDIlib_frame_format_type_progressive;
    f.timecode = NDIlib_send_timecode_synthesize;
    f.p_data = const_cast<uint8_t *>(data);
    f.line_stride_in_bytes = w;
    f.p_metadata = nullptr;
    m_ndi->send_send_video_v2(static_cast<NDIlib_send_instance_t>(m_send), &f);  // copies before returning
    m_last_w = w;
    m_last_h = h;
}

void NdiSender::send_black(int w, int h)
{
    if (w <= 0 || h <= 0) { w = 1280; h = 720; }
    std::vector<uint8_t> yb(static_cast<size_t>(w) * h, 16), cb(static_cast<size_t>(w / 2) * (h / 2), 128);
    send_i420(w, h, yb.data(), w, cb.data(), w / 2, cb.data(), w / 2);
}

void NdiSender::block_i420(bool blocked)
{
    std::lock_guard<std::mutex> lk(m_video_mtx);
    m_i420_blocked = blocked;
}

void NdiSender::send_bgra(int w, int h, const uint8_t *bgra, int stride)
{
    if (!m_open || w <= 0 || h <= 0 || !bgra || stride < w * 4) return;
    std::lock_guard<std::mutex> lk(m_video_mtx);
    const Overlay ov = overlay();   // lock order: video, then overlay
    if (!m_send) return;
    m_new_frame_ms = steady_ms();
    if (!m_keep_last) {
        if (m_kind == 2) m_kind = 0;
        send_bgra_locked(w, h, bgra, stride, ov);
        return;
    }
    const size_t row = static_cast<size_t>(w) * 4;
    m_last_bgra.resize(row * h);
    for (int r = 0; r < h; ++r) std::memcpy(&m_last_bgra[row * r], bgra + static_cast<size_t>(stride) * r, row);
    m_kind = 2;
    m_kind_w = w;
    m_kind_h = h;
    send_bgra_locked(w, h, m_last_bgra.data(), w * 4, ov);
}

void NdiSender::send_bgra_locked(int w, int h, const uint8_t *bgra, int stride, const Overlay &ov)
{
    const uint8_t *data = bgra;
    const OverlayLayer *layer = layer_for(ov, w, h);
    if (layer && !layer->bgra.image.empty()) {
        m_out.assign(bgra, bgra + static_cast<size_t>(stride) * h);
        blend_bgra(m_out.data(), w, h, stride, layer->bgra);
        data = m_out.data();
    }
    NDIlib_video_frame_v2_t f{};
    f.xres = w;
    f.yres = h;
    f.FourCC = NDIlib_FourCC_video_type_BGRA;
    f.frame_rate_N = 30000;
    f.frame_rate_D = 1001;
    f.picture_aspect_ratio = 0.0f;
    f.frame_format_type = NDIlib_frame_format_type_progressive;
    f.timecode = NDIlib_send_timecode_synthesize;
    f.p_data = const_cast<uint8_t *>(data);
    f.line_stride_in_bytes = stride;
    f.p_metadata = nullptr;
    m_ndi->send_send_video_v2(static_cast<NDIlib_send_instance_t>(m_send), &f);  // copies before returning
    m_last_w = w;
    m_last_h = h;
}

bool NdiSender::resend_if_idle()
{
    {
        std::lock_guard<std::mutex> lk(m_video_mtx);
        if (m_kind == 1 && ms_since_new_frame() < 150) return false;   // live video carries the overlay
    }
    return resend_last();
}

bool NdiSender::resend_last()
{
    if (!m_open) return false;
    std::lock_guard<std::mutex> lk(m_video_mtx);
    const Overlay ov = overlay();   // lock order: video, then overlay
    if (!m_send) return false;
    if (m_kind == 1 && !m_i420_blocked) {
        send_i420_locked(m_kind_w, m_kind_h, ov);
        return true;
    }
    if (m_kind == 2) {
        send_bgra_locked(m_kind_w, m_kind_h, m_last_bgra.data(), m_kind_w * 4, ov);
        return true;
    }
    return false;
}

void NdiSender::send_audio_s16(const int16_t *pcm, int frames, int channels, int sample_rate)
{
    if (!m_open || !pcm || frames <= 0 || channels <= 0) return;
    std::lock_guard<std::mutex> lk(m_audio_mtx);
    if (!m_send) return;
    NDIlib_audio_frame_interleaved_16s_t a{};
    a.sample_rate = sample_rate;
    a.no_channels = channels;
    a.no_samples = frames;
    a.timecode = NDIlib_send_timecode_synthesize;
    a.reference_level = 0;   // NDI's guidance for senders
    a.p_data = const_cast<int16_t *>(pcm);
    m_ndi->util_send_send_audio_interleaved_16s(static_cast<NDIlib_send_instance_t>(m_send), &a);
}

int NdiSender::connections()
{
    if (!m_open) return 0;
    std::lock_guard<std::mutex> lk(m_video_mtx);
    if (!m_send) return 0;
    return m_ndi->send_get_no_connections(static_cast<NDIlib_send_instance_t>(m_send), 0);
}
