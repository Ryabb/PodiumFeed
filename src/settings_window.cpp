// Settings window (Win32). See settings_window.h.
//
// Windows 11 Settings-style window, light or dark: a sidebar with one page per
// group of settings, rounded cards with one row per setting, and on the Meeting
// page the join form, or (while the bot runs) who the feed is showing.
// Everything is drawn with Direct2D (ui_gfx); text boxes are native EDIT
// controls without a border, sitting on painted boxes. Changes save to .env
// automatically.
#include "settings_window.h"

#if !defined(_WIN32)

#include <cstdio>

int run_settings_window(const std::string &)
{
    std::fprintf(stderr, "The settings window is only available on Windows. Run with --help for the options.\n");
    return 1;
}

bool relaunch_without_console() { return false; }

#else

#include "app_resource.h"
#include "app_version.h"
#include "config.h"
#include "settings_form.h"
#include "sign_in.h"
#include "tray.h"
#include "ui_gfx.h"
#include "ui_model.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
// Modern-looking controls (Common Controls 6).
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace fs = std::filesystem;
using gfx::Rect;
using gfx::xywh;
namespace glyph = gfx::glyph;

namespace {

// ---- text helpers ------------------------------------------------------------

std::wstring W(const std::string &s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string U8(const std::wstring &w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring window_text(HWND h)
{
    const int n = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, &s[0], n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
}

std::string trimmed(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

std::wstring now_hms()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t b[16];
    swprintf_s(b, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    return b;
}

// ---- ids, sizes ----------------------------------------------------------------

constexpr const wchar_t *kAppTitle = L"SimpleSpeaker Feed";
constexpr const wchar_t *kVersion = APP_VERSION_WSTR;
constexpr UINT WM_APP_LINE = WM_APP + 1;   // lParam = new std::string (one output line of the bot)
constexpr UINT WM_APP_EXIT = WM_APP + 2;   // wParam = bot exit code
constexpr UINT WM_APP_SIGNIN = WM_APP + 3; // wParam = 1 if signed in, lParam = new std::string (error)
constexpr UINT_PTR TIMER_KILL = 1, TIMER_SAVE = 2, TIMER_TICK = 3, TIMER_DEMO = 4;

// Control ids stay stable: test scripts find the controls by them.
enum : int {
    ID_START = 100,   // Join meeting / Leave meeting
    ID_TEST,          // Send test pattern
    ID_LEAVE,         // Leave meeting / Stop test (while running)
    ID_LOGS,          // open the log folder
    ID_COPY_LOG,
    ID_OPEN_FOLDER,
    ID_LOG_EDIT,
    ID_SIGN_IN,       // Sign in with Zoom / Sign out / Cancel
    ID_NAV = 300,       // + page
    ID_FIELD = 1000,    // + field index
    ID_EXTRA = 2000,    // + field index (Show passcode / Browse)
};

// Layout in 96-dpi units (DIPs).
constexpr float kW = 860, kH = 640;                       // client area
constexpr float kSideW = 248, kNavX = 8, kNavW = kSideW - 16, kNavH = 38;
constexpr float kCX = kSideW + 16, kCR = kW - 28, kCW = kCR - kCX;   // content column
constexpr float kCY = 76;                                 // content top (under the page title)
constexpr float kRowH = 64, kBoxH = 32, kPad = 3;         // kPad: focus-ring margin around custom controls

enum Page { P_MEETING, P_OUTPUT, P_SWITCH, P_IDLE, P_CHAT, P_LOG, P_ABOUT, P_COUNT };
struct PageDef {
    const wchar_t *title;
    wchar_t icon;
};
const PageDef kPages[P_COUNT] = {
    {L"Meeting", glyph::Video},          {L"Video output", glyph::Tv},  {L"Speaker switching", glyph::Switch},
    {L"When nobody talks", glyph::Moon}, {L"Chat pop-ups", glyph::Chat}, {L"Activity log", glyph::Document},
    {L"About", glyph::Info},
};

// How each .env setting appears (FieldDef in settings_form has the kind and choices).
struct RowDef {
    const char *key;
    Page page;
    wchar_t icon;
    const wchar_t *title;
    const wchar_t *desc;
    const wchar_t *unit;   // shown inside number boxes
    float ctl_w;           // width of the box (0 = toggle)
    const wchar_t *err;    // numbers: shown when the value is out of range
};
const RowDef kRows[] = {
    {"MEETING_ID", P_MEETING, glyph::Video, L"Meeting ID", L"Spaces and dashes are fine", nullptr, 260, nullptr},
    {"MEETING_PASSCODE", P_MEETING, glyph::Permissions, L"Passcode", L"Leave empty if there is none", nullptr, 260, nullptr},
    {"BOT_NAME", P_MEETING, glyph::Contact, L"Bot name", L"Shown in the Zoom participant list", nullptr, 260, nullptr},

    {"NDI_NAME", P_OUTPUT, glyph::Tv, L"NDI source name", L"The name of the speaker source in OBS", nullptr, 260, nullptr},
    {"RESOLUTION", P_OUTPUT, glyph::Video, L"Resolution", L"Size of the speaker video", nullptr, 260, nullptr},
    {"SEND_AUDIO", P_OUTPUT, glyph::Volume, L"Meeting audio", L"Send the mixed meeting audio with the video", nullptr, 0, nullptr},

    {"SWITCH_DELAY_MS", P_SWITCH, glyph::Recent, L"Switch delay",
     L"Someone must be the loudest this long before the feed cuts to them", L"ms", 140, L"Use a number from 0 to 10000"},
    {"MIN_HOLD_MS", P_SWITCH, glyph::Pause, L"Minimum time on a speaker", L"Stops the feed flicking back and forth",
     L"ms", 140, L"Use a number from 0 to 60000"},
    {"SILENCE_DB", P_SWITCH, glyph::Mute, L"Silence level", L"Anything quieter doesn't count as talking", L"dB", 140,
     L"Use a number from -90 to 0, e.g. -45"},
    {"NO_CAMERA", P_SWITCH, glyph::Contact, L"Camera-off speakers", L"What to show when the person talking has no video",
     nullptr, 260, nullptr},

    {"IDLE", P_IDLE, glyph::Moon, L"Show", L"What the feed shows when nobody is talking", nullptr, 260, nullptr},
    {"IDLE_IMAGE", P_IDLE, glyph::Picture, L"Picture file", L"PNG or JPG, in the program folder or a full path", nullptr,
     260, nullptr},
    {"IDLE_AFTER_MS", P_IDLE, glyph::Recent, L"After", L"Silence this long before switching to it", L"ms", 140,
     L"Use a number from 0 to 600000"},

    {"CHAT", P_CHAT, glyph::Chat, L"Chat messages", L"Show Zoom chat as pop-ups in the bottom-left corner", nullptr, 260,
     nullptr},
    {"CHAT_NDI_NAME", P_CHAT, glyph::Tv, L"Chat source name", L"The name of the chat source in OBS", nullptr, 260, nullptr},
    {"CHAT_SHOW_SECONDS", P_CHAT, glyph::Clock, L"Time on screen", L"How long each message stays up", L"sec", 140,
     L"Use a number from 2 to 600"},
    {"CHAT_MAX", P_CHAT, glyph::Message, L"Messages at once", L"How many pop-ups can be on screen together", nullptr, 140,
     L"Use a number from 1 to 8"},
    {"CHAT_ZOOM", P_CHAT, glyph::Zoom, L"Size", L"Bigger or smaller pop-ups: 150 = half again as big", L"%", 140,
     L"Use a number from 50 to 300"},
    {"CHAT_PRIVATE", P_CHAT, glyph::Lock, L"Private messages", L"Also show messages sent privately to the bot", nullptr, 0,
     nullptr},

    {"THEME", P_ABOUT, glyph::Color, L"Theme", L"Colours of this window", nullptr, 260, nullptr},
};

// ---- state ---------------------------------------------------------------------

enum class Kind { Nav, Button, Toggle, Drop, IconBtn, Link };
enum class Surface { Bg, Side, Card, Foot, Field };

struct Field;
struct Ctl {
    HWND hwnd = nullptr;
    Kind kind = Kind::Button;
    int id = 0;
    std::wstring text;
    wchar_t icon = 0;
    gfx::Btn style = gfx::Btn::Secondary;
    Surface surface = Surface::Card;
    int page = -1;            // Nav
    Field *field = nullptr;   // Toggle / Drop / IconBtn
    bool hot = false, down = false, tracking = false;
};

struct Field {
    const FieldDef *def = nullptr;
    const RowDef *row = nullptr;
    int index = 0;
    HWND edit = nullptr;    // Text / Password / Number / File
    Ctl *ctl = nullptr;     // Choice (Drop) / Check (Toggle)
    Ctl *extra = nullptr;   // Show passcode / Browse
    int choice = 0;
    bool on = false;
    bool enabled = true;     // false: not used with the other settings (e.g. picture file when IDLE=hold)
    bool show_pwd = false;
    std::wstring error;
    Rect row_r{}, box_r{};
};

struct Event {
    std::wstring time, text;
};

struct Geo {
    Rect status{}, form{}, foot{}, hero{}, hint{}, stats{}, act_head{}, act{}, lock{}, banner{}, card{}, note{}, about{},
        logcard{};
    Rect sdk_row{}, file_row{};
};

struct App {
    HWND hwnd = nullptr, log = nullptr, drop = nullptr;
    int dpi = 96;
    bool dark = false;
    ui::Theme theme = ui::Theme::System;
    Page page = P_MEETING;
    std::vector<Field> fields;
    std::vector<std::unique_ptr<Ctl>> ctls;
    Ctl *nav[P_COUNT] = {};
    Ctl *btn_join = nullptr, *btn_test = nullptr, *btn_leave = nullptr, *link_logs = nullptr, *btn_log_open = nullptr,
        *btn_log_copy = nullptr, *btn_folder = nullptr, *btn_signin = nullptr;
    HFONT edit_font = nullptr, mono_font = nullptr;
    int edit_h = 18;
    HBRUSH br_field = nullptr, br_card = nullptr;
    HICON icon_side = nullptr, icon_about = nullptr;
    Geo geo;
    bool kb = false;   // last input was the keyboard: show focus rings
    Field *focus_field = nullptr;
    Field *drop_field = nullptr;
    int drop_hot = -1;

    fs::path exe_dir, env_path;
    bool have_sdk_keys = false;
    // "Sign in with Zoom" (used when .env has no Client ID/Secret).
    std::string service;            // the sign-in service, "" = none in this copy
    bool signed_in = false;
    bool signing_in = false;        // the browser sign-in is running
    std::atomic<bool> signin_cancel{false};
    std::wstring signin_error;      // why the last sign-in didn't finish
    bool loading = false, dirty = false, closing = false;
    bool env_unreadable = false;   // the .env couldn't be read at start: never overwrite it
    std::wstring save_error;
    std::wstring laid_hint;        // the hint strip layout() made room for

    // The running bot.
    HANDLE proc = nullptr, stdin_w = nullptr;
    std::thread reader;
    bool running = false, test_run = false, stopping = false, killed = false;
    std::string meeting_code, meeting_text, last_error, speaker_code, speaker_text;
    std::string run_meeting, run_ndi, run_bot;   // what this run joined with
    ULONGLONG started_at = 0, live_since = 0;
    std::string end_code;     // after a run: "failed", or "" (stopped normally)
    std::wstring end_text;
    std::string notified;     // error text already shown as a notification
    std::deque<Event> events;
    std::deque<std::wstring> log_lines;

    // Development screenshots (ZSN_UI_SHOTS=<folder>): no bot, nothing saved.
    bool demo = false;
    fs::path demo_dir;
    int demo_step = 0;
};
App g;

// Joining needs the .env Client ID/Secret, or a Zoom sign-in through the sign-in service.
bool can_join() { return g.have_sdk_keys || (!g.service.empty() && g.signed_in); }
// The Sign in button is offered when the sign-in service is what joining will use.
bool signin_offered() { return !g.have_sdk_keys && !g.service.empty(); }

int S(float v) { return static_cast<int>(v * g.dpi / 96.0f + 0.5f); }
const ui::Palette &pal() { return ui::palette(g.dark); }

uint32_t surface_color(Surface s)
{
    const ui::Palette &p = pal();
    switch (s) {
    case Surface::Side: return p.side;
    case Surface::Card: return p.card;
    case Surface::Foot: return p.foot;
    case Surface::Field: return p.field;
    default: return p.bg;
    }
}

COLORREF cref(uint32_t rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

Field *field(const char *key)
{
    for (Field &f : g.fields)
        if (std::strcmp(f.def->key, key) == 0) return &f;
    return nullptr;
}

std::string value_of(const Field &f)
{
    switch (f.def->kind) {
    case FieldKind::Choice: return f.def->choices[static_cast<size_t>(f.choice)].value;
    case FieldKind::Check: return f.on ? "true" : "false";
    default: return trimmed(U8(window_text(f.edit)));
    }
}

std::string value(const char *key)
{
    const Field *f = field(key);
    return f ? value_of(*f) : std::string();
}

ui::Phase phase()
{
    if (!g.running) return g.end_code == "failed" ? ui::Phase::Failed : ui::Phase::Idle;
    if (g.stopping) return ui::Phase::Leaving;
    return ui::phase_for(g.meeting_code, true, g.test_run);
}

bool locked() { return g.running; }
// While the bot runs its settings are locked; the window's own theme is not.
bool field_locked(const Field &f) { return locked() && std::strcmp(f.def->key, "THEME") != 0; }

void invalidate(const Rect &r)
{
    RECT rc{S(r.left) - 2, S(r.top) - 2, S(r.right) + 2, S(r.bottom) + 2};
    InvalidateRect(g.hwnd, &rc, FALSE);
}

void layout();
void refresh_status();
void field_changed(Field &f);
void start(bool test);
void stop();
void close_drop();
void open_drop(Field &f);
void show_page(Page p);

// ---- theme ---------------------------------------------------------------------

bool windows_apps_dark()
{
    DWORD v = 1, n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n) != ERROR_SUCCESS)
        return false;
    return v == 0;
}

void apply_theme()
{
    g.dark = ui::theme_is_dark(g.theme, windows_apps_dark());
    const ui::Palette &p = pal();
    if (g.br_field) DeleteObject(g.br_field);
    if (g.br_card) DeleteObject(g.br_card);
    g.br_field = CreateSolidBrush(cref(p.field));
    g.br_card = CreateSolidBrush(cref(p.card));
    // Title bar: dark mode + the sidebar's colour, so the window looks like one piece (Windows 11).
    const BOOL dark = g.dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(g.hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark)))
        DwmSetWindowAttribute(g.hwnd, 19, &dark, sizeof dark);   // Windows 10 before 20H1
    const COLORREF cap = cref(p.caption), txt = cref(p.text), border = cref(g.dark ? p.card_line : 0xD9D9D9);
    DwmSetWindowAttribute(g.hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof cap);
    DwmSetWindowAttribute(g.hwnd, 36 /* DWMWA_TEXT_COLOR */, &txt, sizeof txt);
    DwmSetWindowAttribute(g.hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof border);
    if (g.log) SetWindowTheme(g.log, g.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);   // scroll bar
    if (g.drop) {
        const COLORREF line = cref(p.card_line);
        DwmSetWindowAttribute(g.drop, 34, &line, sizeof line);
    }
    tray::set_dark(g.dark);
    RedrawWindow(g.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

// ---- custom controls -------------------------------------------------------------

constexpr const wchar_t *kCtlClass = L"SimpleSpeakerFeed.Control";
constexpr const wchar_t *kDropClass = L"SimpleSpeakerFeed.DropList";

void paint_toggle(gfx::Canvas &c, const ui::Palette &p, const Ctl &k, const Rect &r, bool enabled)
{
    const bool on = k.field && k.field->on;
    const float a = enabled ? 1.0f : 0.45f;
    const float sw = 40, sh = 20, sx = r.right - sw, sy = r.top + (gfx::height(r) - sh) / 2;
    c.text(on ? L"On" : L"Off", D2D1::RectF(r.left, r.top, sx - 12, r.bottom), gfx::ts(14, 400, gfx::Align::Right), p.text, a);
    const Rect s = xywh(sx, sy, sw, sh);
    const float kr = k.hot && enabled ? 7.0f : 6.0f;
    if (on) {
        c.round(s, sh / 2, k.hot && enabled ? p.accent_hover : p.accent, a);
        c.circle(s.right - sh / 2, sy + sh / 2, kr, p.accent_text, a);
    } else {
        c.outline(s, sh / 2, p.toggle_off_line, 1, a);
        c.circle(s.left + sh / 2, sy + sh / 2, kr - 1.5f, p.knob_off, a);
    }
    if (GetFocus() == k.hwnd && g.kb) gfx::draw_focus(c, p, s, sh / 2);
}

void paint_drop(gfx::Canvas &c, const ui::Palette &p, const Ctl &k, const Rect &r, bool enabled)
{
    const float a = enabled ? 1.0f : 0.45f;
    const bool open = g.drop && g.drop_field == k.field;
    c.round(r, 4, k.hot && enabled ? p.btn_hover : p.btn, a);
    c.outline(r, 4, p.btn_line, 1, a);
    std::wstring label;
    if (k.field) label = W(k.field->def->choices[static_cast<size_t>(k.field->choice)].label);
    c.text(label, D2D1::RectF(r.left + 11, r.top, r.right - 34, r.bottom - 1), gfx::ts(14), p.text, a);
    c.icon(glyph::ChevronDown, D2D1::RectF(r.right - 32, r.top, r.right - 8, r.bottom), 10, p.sub, a);
    if (open) c.fill(D2D1::RectF(r.left + 2, r.bottom - 2, r.right - 2, r.bottom), p.accent);
    if (GetFocus() == k.hwnd && g.kb) gfx::draw_focus(c, p, r, 4);
}

void paint_nav(gfx::Canvas &c, const ui::Palette &p, const Ctl &k, const Rect &r)
{
    const bool sel = k.page == g.page;
    if (sel || k.hot) c.round(r, 4, sel ? p.nav_sel : p.nav_hover);
    if (sel && k.hot) c.round(r, 4, p.text, 0.03f);
    if (sel) c.round(xywh(r.left, r.top + (gfx::height(r) - 16) / 2, 3, 16), 1.5f, p.accent);
    c.icon(k.icon, xywh(r.left + 14, r.top, 20, gfx::height(r)), 16, p.text);
    c.text(k.text, D2D1::RectF(r.left + 46, r.top, r.right - 8, r.bottom - 1), gfx::ts(14, sel ? 600 : 400), p.text);
    if (GetFocus() == k.hwnd && g.kb) gfx::draw_focus(c, p, r, 4);
}

void paint_ctl(HWND hwnd, Ctl &k)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    gfx::Canvas c;
    if (c.begin(dc, rc, g.dpi)) {
        const ui::Palette &p = pal();
        c.clear(surface_color(k.surface));
        const float w = static_cast<float>(rc.right - rc.left) * 96.0f / g.dpi,
                    h = static_cast<float>(rc.bottom - rc.top) * 96.0f / g.dpi;
        const Rect r = D2D1::RectF(kPad, kPad, w - kPad, h - kPad);
        const bool enabled = IsWindowEnabled(hwnd) != FALSE;
        const bool focus = GetFocus() == hwnd && g.kb;
        switch (k.kind) {
        case Kind::Nav: paint_nav(c, p, k, r); break;
        case Kind::Toggle: paint_toggle(c, p, k, r, enabled); break;
        case Kind::Drop: paint_drop(c, p, k, r, enabled); break;
        case Kind::Button: {
            gfx::BtnState s;
            s.hot = k.hot;
            s.pressed = k.down && k.hot;
            s.enabled = enabled;
            s.focus = focus;
            gfx::draw_button(c, p, r, k.text, k.icon, k.style, s);
            break;
        }
        case Kind::IconBtn: {
            if (k.hot && enabled) c.round(r, 4, p.nav_hover);
            wchar_t gl = k.icon;
            if (k.field && k.field->def->kind == FieldKind::Password) gl = k.field->show_pwd ? glyph::Hide : glyph::Eye;
            c.icon(gl, r, 14, p.sub, enabled ? 1.0f : 0.45f);
            if (focus) gfx::draw_focus(c, p, r, 4);
            break;
        }
        case Kind::Link: {
            const gfx::TextStyle st = gfx::ts(13, 400, gfx::Align::Right);
            c.text(k.text, r, st, enabled ? p.accent : p.dim);
            if (k.hot && enabled) {
                const float tw = gfx::text_width(k.text, st);
                c.line(r.right - tw, r.bottom - 4, r.right, r.bottom - 4, p.accent, 1);
            }
            if (focus) gfx::draw_focus(c, p, r, 4);
            break;
        }
        }
        c.end();
    }
    EndPaint(hwnd, &ps);
}

void click(Ctl &k);

LRESULT CALLBACK ctl_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Ctl *k = reinterpret_cast<Ctl *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!k) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: paint_ctl(hwnd, *k); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:
        if (!k->tracking) {
            TRACKMOUSEEVENT tme{static_cast<DWORD>(sizeof tme), TME_LEAVE, hwnd, 0};
            k->tracking = TrackMouseEvent(&tme) != FALSE;
        }
        if (!k->hot) {
            k->hot = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        k->tracking = false;
        k->hot = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, k->kind == Kind::Link ? IDC_HAND : IDC_ARROW));
        return TRUE;
    case WM_LBUTTONDOWN:
        g.kb = false;
        k->down = true;
        SetCapture(hwnd);
        if (k->kind != Kind::IconBtn) SetFocus(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const bool was = k->down;
        k->down = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        RECT rc;
        GetClientRect(hwnd, &rc);
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        InvalidateRect(hwnd, nullptr, FALSE);
        if (was && PtInRect(&rc, pt)) click(*k);
        return 0;
    }
    case WM_CAPTURECHANGED:
        k->down = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_KEYDOWN:
        if (wp == VK_SPACE) {
            if (!(lp & (1 << 30))) click(*k);   // not on auto-repeat
            return 0;
        }
        if (k->kind == Kind::Drop && k->field && (wp == VK_UP || wp == VK_DOWN)) {
            Field &f = *k->field;
            const int n = static_cast<int>(f.def->choices.size());
            if (g.drop) {
                g.drop_hot = std::max(0, std::min(n - 1, g.drop_hot + (wp == VK_DOWN ? 1 : -1)));
                InvalidateRect(g.drop, nullptr, FALSE);
            } else {
                const int c = std::max(0, std::min(n - 1, f.choice + (wp == VK_DOWN ? 1 : -1)));
                if (c != f.choice) {
                    f.choice = c;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    field_changed(f);
                }
            }
            return 0;
        }
        if (k->kind == Kind::Nav && (wp == VK_UP || wp == VK_DOWN)) {
            const int p = std::max(0, std::min(P_COUNT - 1, k->page + (wp == VK_DOWN ? 1 : -1)));
            g.kb = true;
            show_page(static_cast<Page>(p));
            SetFocus(g.nav[p]->hwnd);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wp == L' ') return 0;
        break;
    case WM_KILLFOCUS:
        if (k->kind == Kind::Drop && g.drop_field == k->field) close_drop();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS:
    case WM_ENABLE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

Ctl *make_ctl(Kind kind, int id, const std::wstring &text, wchar_t icon, Surface s, DWORD extra_style = WS_TABSTOP)
{
    auto k = std::make_unique<Ctl>();
    k->kind = kind;
    k->id = id;
    k->text = text;
    k->icon = icon;
    k->surface = s;
    k->hwnd = CreateWindowExW(0, kCtlClass, text.c_str(), WS_CHILD | extra_style, 0, 0, 10, 10, g.hwnd,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SetWindowLongPtrW(k->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(k.get()));
    g.ctls.push_back(std::move(k));
    return g.ctls.back().get();
}

Ctl *make_button(int id, const std::wstring &text, wchar_t icon, gfx::Btn style, Surface s)
{
    Ctl *k = make_ctl(Kind::Button, id, text, icon, s);
    k->style = style;
    return k;
}

// Shows (and places) a child at r (DIPs), or hides it.
void put(HWND h, bool show, const Rect &r = Rect{})
{
    if (!h) return;
    if (show)
        SetWindowPos(h, nullptr, S(r.left), S(r.top), S(r.right) - S(r.left), S(r.bottom) - S(r.top),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    else if (IsWindowVisible(h))
        ShowWindow(h, SW_HIDE);
}
// Custom controls get kPad around their visual rect for the focus ring.
void put(Ctl *k, bool show, const Rect &r = Rect{})
{
    if (k) put(k->hwnd, show, gfx::inset(r, -kPad, -kPad));
}

// ---- drop-down list --------------------------------------------------------------

constexpr float kItemH = 36;

Rect drop_item(int i) { return xywh(4, 4 + i * kItemH, 0, kItemH); }

void paint_drop_list(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    gfx::Canvas c;
    if (g.drop_field && c.begin(dc, rc, g.dpi)) {
        const ui::Palette &p = pal();
        c.clear(g.dark ? p.btn : p.card);
        const float w = static_cast<float>(rc.right - rc.left) * 96.0f / g.dpi;
        const Field &f = *g.drop_field;
        for (size_t i = 0; i < f.def->choices.size(); ++i) {
            Rect r = drop_item(static_cast<int>(i));
            r.right = w - 4;
            const bool sel = static_cast<int>(i) == f.choice, hot = static_cast<int>(i) == g.drop_hot;
            if (sel || hot) c.round(r, 4, hot ? p.nav_hover : p.nav_sel);
            if (sel && hot) c.round(r, 4, p.text, 0.04f);
            if (sel) c.round(xywh(r.left, r.top + 10, 3, 16), 1.5f, p.accent);
            c.text(W(f.def->choices[i].label), D2D1::RectF(r.left + 12, r.top, r.right - 8, r.bottom - 1), gfx::ts(14),
                   p.text);
        }
        c.end();
    }
    EndPaint(hwnd, &ps);
}

int drop_hit(LPARAM lp)
{
    if (!g.drop_field) return -1;
    const float y = static_cast<short>(HIWORD(lp)) * 96.0f / g.dpi;
    RECT rc;
    GetClientRect(g.drop, &rc);
    const float x = static_cast<short>(LOWORD(lp)) * 96.0f / g.dpi, w = static_cast<float>(rc.right) * 96.0f / g.dpi;
    if (x < 0 || x >= w) return -1;
    const int i = static_cast<int>((y - 4) / kItemH);
    return y >= 4 && i >= 0 && i < static_cast<int>(g.drop_field->def->choices.size()) ? i : -1;
}

void choose_drop(int i)
{
    Field *f = g.drop_field;
    close_drop();
    if (!f || i < 0 || i == f->choice) return;
    f->choice = i;
    if (f->ctl) InvalidateRect(f->ctl->hwnd, nullptr, FALSE);
    field_changed(*f);
}

LRESULT CALLBACK drop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: paint_drop_list(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const int i = drop_hit(lp);
        if (i != g.drop_hot && i >= 0) {
            g.drop_hot = i;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        if (!PtInRect(&rc, pt)) close_drop();   // a click anywhere else closes it
        return 0;
    }
    case WM_LBUTTONUP: {
        const int i = drop_hit(lp);
        if (i >= 0) choose_drop(i);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lp) != hwnd && g.drop == hwnd) close_drop();
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void close_drop()
{
    if (!g.drop) return;
    HWND d = g.drop;
    Field *f = g.drop_field;
    g.drop = nullptr;
    g.drop_field = nullptr;
    if (GetCapture() == d) ReleaseCapture();
    DestroyWindow(d);
    if (f && f->ctl) InvalidateRect(f->ctl->hwnd, nullptr, FALSE);
}

void open_drop(Field &f)
{
    close_drop();
    if (!f.ctl) return;
    const int n = static_cast<int>(f.def->choices.size());
    const float h = 8 + n * kItemH, w = gfx::width(f.box_r);
    POINT pt{S(f.box_r.left), S(f.box_r.bottom + 4)};
    ClientToScreen(g.hwnd, &pt);
    // Not enough room below: open above the box.
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    if (pt.y + S(h) > mi.rcWork.bottom) {
        POINT up{S(f.box_r.left), S(f.box_r.top - 4 - h)};
        ClientToScreen(g.hwnd, &up);
        pt = up;
    }
    g.drop_field = &f;
    g.drop_hot = f.choice;
    g.drop = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kDropClass, L"", WS_POPUP,
                             static_cast<int>(pt.x), static_cast<int>(pt.y), S(w), S(h), g.hwnd, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!g.drop) {
        g.drop_field = nullptr;
        return;
    }
    const int round = 2;   // DWMWCP_ROUND
    DwmSetWindowAttribute(g.drop, 33, &round, sizeof round);
    const COLORREF line = cref(pal().card_line);
    DwmSetWindowAttribute(g.drop, 34, &line, sizeof line);
    ShowWindow(g.drop, SW_SHOWNOACTIVATE);
    SetCapture(g.drop);
    InvalidateRect(f.ctl->hwnd, nullptr, FALSE);
}

// ---- fields ----------------------------------------------------------------------

std::wstring field_error(const Field &f, bool starting)
{
    if (!f.enabled) return {};
    const std::string k = f.def->key, v = value_of(f);
    if (k == "MEETING_ID") {
        if (v.empty()) return starting ? L"Enter the meeting ID" : L"";
        if (normalize_meeting_id(v).empty()) return L"Should be 9 to 12 digits (spaces and dashes are fine)";
    }
    if ((k == "BOT_NAME" || k == "NDI_NAME") && v.empty()) return L"Can't be empty";
    if (k == "CHAT_NDI_NAME") {
        if (v.empty()) return L"Can't be empty";
        if (_stricmp(v.c_str(), value("NDI_NAME").c_str()) == 0) return L"Must differ from the NDI source name";
    }
    if (k == "IDLE_IMAGE" && v.empty()) return L"Choose a picture";
    if (f.def->kind == FieldKind::Number) {
        Config c;
        const std::string problems = c.apply({{k, v}});
        if (v.empty() || problems.find(k + " has an invalid value") != std::string::npos)
            return f.row->err ? f.row->err : L"Not a valid number";
    }
    return {};
}

// Grey out settings that don't apply with the current choices; lock everything while running.
void update_dependencies()
{
    const std::string idle = value("IDLE"), chat = value("CHAT");
    for (Field &f : g.fields) {
        const std::string k = f.def->key;
        bool on = true;
        if (k == "IDLE_IMAGE") on = idle == "image";
        if (k == "IDLE_AFTER_MS") on = idle != "hold";
        if (k.compare(0, 5, "CHAT_") == 0) on = chat != "off";
        if (k == "CHAT_NDI_NAME") on = chat == "source";
        f.enabled = on;
        const bool edit = on && !field_locked(f);
        if (f.edit) {
            SendMessageW(f.edit, EM_SETREADONLY, edit ? FALSE : TRUE, 0);
            LONG_PTR st = GetWindowLongPtrW(f.edit, GWL_STYLE);
            st = edit ? (st | WS_TABSTOP) : (st & ~static_cast<LONG_PTR>(WS_TABSTOP));
            SetWindowLongPtrW(f.edit, GWL_STYLE, st);
            InvalidateRect(f.edit, nullptr, TRUE);
        }
        if (f.ctl) EnableWindow(f.ctl->hwnd, edit);
        if (f.extra) EnableWindow(f.extra->hwnd, edit || (f.def->kind == FieldKind::Password && on));
    }
}

void check_fields(bool starting)
{
    for (Field &f : g.fields) {
        std::wstring e = field_error(f, starting);
        if (e != f.error) {
            f.error = e;
            if (f.row->page == g.page) invalidate(f.row_r);
        }
    }
}

// Values to write: a bad value keeps what's in the file. Greyed-out settings are
// still saved (they come back when switched on), but only if they parse.
std::map<std::string, std::string> values_to_save()
{
    std::map<std::string, std::string> v;
    for (const Field &f : g.fields) {
        bool ok = field_error(f, false).empty();
        if (ok && !f.enabled && f.def->kind == FieldKind::Number) {
            Field on = f;
            on.enabled = true;
            ok = field_error(on, false).empty();
        }
        if (ok) v[f.def->key] = value_of(f);
    }
    return v;
}

void set_value(Field &f, const std::string &v)
{
    switch (f.def->kind) {
    case FieldKind::Choice:
        f.choice = 0;
        for (size_t i = 0; i < f.def->choices.size(); ++i)
            if (v == f.def->choices[i].value) f.choice = static_cast<int>(i);
        if (f.ctl) InvalidateRect(f.ctl->hwnd, nullptr, FALSE);
        break;
    case FieldKind::Check:
        f.on = v == "true";
        if (f.ctl) InvalidateRect(f.ctl->hwnd, nullptr, FALSE);
        break;
    default: SetWindowTextW(f.edit, W(v).c_str()); break;
    }
}

// ---- .env ------------------------------------------------------------------------

// False if the file exists but can't be read (then it must not be overwritten).
bool read_env_text(std::string &text)
{
    text.clear();
    std::error_code ec;
    if (!fs::exists(g.env_path, ec)) return true;
    std::ifstream f(g.env_path, std::ios::binary);   // (a wide path: folders may have any name)
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    text = ss.str();
    return true;
}

void load_form()
{
    Config cfg;
    std::string text;
    g.env_unreadable = !read_env_text(text);
    if (g.env_unreadable)
        g.save_error = L"Couldn't read " + g.env_path.wstring() +
                       L", so nothing will be saved. Close the program that has it open, then reopen this window.";
    cfg.apply(parse_env(text));
    g.have_sdk_keys = !cfg.client_id.empty() && !cfg.client_secret.empty();
    g.service = sign_in::service_url(cfg.sign_in_service);
    g.signed_in = sign_in::is_signed_in(g.service);
    g.loading = true;
    const auto values = config_values(cfg);
    for (Field &f : g.fields) {
        auto it = values.find(f.def->key);
        set_value(f, it == values.end() ? std::string() : it->second);
    }
    g.loading = false;
    g.dirty = false;
    g.theme = ui::parse_theme(cfg.theme);
    update_dependencies();
    check_fields(false);
}

// Writes the form into .env. Returns false (and shows why under the settings) on failure.
bool save_now()
{
    KillTimer(g.hwnd, TIMER_SAVE);
    if (g.demo) {
        g.dirty = false;
        return true;
    }
    std::wstring err;
    std::string before;
    if (g.env_unreadable) {   // the form shows defaults, not the file: writing them would wipe it
        err = g.save_error;
    } else if (!read_env_text(before)) {
        err = L"Couldn't read " + g.env_path.wstring() + L". Is it open in another program?";
    } else {
        // The SDK key may have been added to the file while the window is open.
        Config now;
        now.apply(parse_env(before));
        const bool keys = !now.client_id.empty() && !now.client_secret.empty();
        if (keys != g.have_sdk_keys) {
            g.have_sdk_keys = keys;
            if (g.page == P_MEETING && !g.running) layout();
        }
        const std::string after = update_env_text(before, values_to_save());
        if (after != before) {
            // Write a new file and swap it in, so a failed write never leaves half a .env.
            fs::path tmp = g.env_path;
            tmp += L".saving";
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f << after;
            f.close();
            std::error_code ec;
            bool ok = static_cast<bool>(f);
            if (ok) {
                ok = fs::exists(g.env_path, ec)
                         ? ReplaceFileW(g.env_path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS,
                                        nullptr, nullptr) != 0   // keeps the file's permissions
                         : MoveFileExW(tmp.c_str(), g.env_path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
            }
            if (!ok) fs::remove(tmp, ec);
            if (!ok) err = L"Couldn't save to " + g.env_path.wstring() + L". Is the folder read-only?";
        }
    }
    if (err != g.save_error) {
        g.save_error = err;
        invalidate(g.geo.note);
    }
    if (err.empty()) g.dirty = false;
    return err.empty();
}

void field_changed(Field &f)
{
    if (g.loading) return;
    const std::string k = f.def->key;
    if (k == "IDLE" || k == "CHAT") {
        update_dependencies();
        if (g.page == f.row->page) InvalidateRect(g.hwnd, nullptr, FALSE);
    }
    if (k == "THEME") {
        g.theme = ui::parse_theme(value_of(f));
        apply_theme();
    }
    check_fields(false);
    if (k == "NDI_NAME" || k == "BOT_NAME") invalidate(g.geo.status);
    g.dirty = true;
    SetTimer(g.hwnd, TIMER_SAVE, 700, nullptr);
}

// ---- status ------------------------------------------------------------------------

void add_event(const std::wstring &text)
{
    if (text.empty() || (!g.events.empty() && g.events.back().text == text)) return;
    g.events.push_back({now_hms(), text});
    while (g.events.size() > 50) g.events.pop_front();
    if (g.page == P_MEETING) invalidate(g.geo.act);
}

void add_log(const std::wstring &line)
{
    g.log_lines.push_back(line);
    while (g.log_lines.size() > 400) g.log_lines.pop_front();
    if (GetWindowTextLengthW(g.log) > 80000) {
        std::wstring all;
        for (const std::wstring &l : g.log_lines) all += l + L"\r\n";
        SetWindowTextW(g.log, all.c_str());
    } else {
        const std::wstring add = line + L"\r\n";
        const int end = GetWindowTextLengthW(g.log);
        SendMessageW(g.log, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
        SendMessageW(g.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(add.c_str()));
    }
    SendMessageW(g.log, WM_VSCROLL, SB_BOTTOM, 0);
    if (g.page == P_LOG && g.log_lines.size() == 1) layout();   // the "nothing yet" text goes
}

struct StatusCard {
    wchar_t icon;
    uint32_t bg, fg;
    std::wstring title, sub;
};

StatusCard status_card()
{
    const ui::Palette &p = pal();
    if (g.end_code == "failed") return {glyph::Error, p.err_bg, p.err_fg, g.end_text, L"Check the settings, then join again."};
    if (signin_offered() && !g.signed_in) {
        if (g.signing_in)
            return {glyph::Key, p.wait_bg, p.wait_fg, L"Finish signing in in your browser",
                    L"Zoom's sign-in page is open. Sign in there and click Allow, then come back here."};
        if (!g.signin_error.empty())
            return {glyph::Error, p.err_bg, p.err_fg, L"Sign-in didn't finish", g.signin_error};
        return {glyph::Key, p.wait_bg, p.wait_fg, L"Sign in with Zoom",
                L"The bot joins meetings on behalf of your Zoom user. You only sign in once on this PC. The test "
                L"pattern works without it."};
    }
    if (!can_join())
        return {glyph::Warning, p.wait_bg, p.wait_fg, L"Zoom SDK key missing",
                L"Add ZOOM_SDK_CLIENT_ID and ZOOM_SDK_CLIENT_SECRET to the .env file next to the program. The test "
                L"pattern works without them."};
    if (!g.end_text.empty()) return {glyph::Check, p.badge, p.sub, g.end_text, L"Ready to join again."};
    return {glyph::Check, p.live_bg, p.live_fg, L"Ready to join",
            (g.have_sdk_keys ? L"Zoom SDK key found" : L"Signed in with Zoom") + std::wstring(L" \x00B7 sends to OBS as ") +
                W(value("NDI_NAME"))};
}

struct HeroView {
    ui::Phase phase = ui::Phase::Idle;
    std::wstring title, sub, hint;   // hint: what to do now (shown in a strip under the headline)
    std::string name, initials;
    wchar_t icon = 0;
    uint32_t ring = 0;
};

HeroView hero_view()
{
    HeroView h;
    h.phase = phase();
    const ui::Palette &p = pal();
    if (h.phase == ui::Phase::Live) {
        const ui::ShowingView v = ui::showing_view(g.speaker_code, g.speaker_text);
        h.title = W(v.title);
        h.sub = W(v.subtitle);
        if (v.person) {
            h.name = v.title;
            h.initials = v.initials;
            h.ring = p.green;
        }
        h.icon = glyph::Pause;
    } else if (h.phase == ui::Phase::Test) {
        h.title = L"Test pattern";
        h.sub = L"Colour bars and a tone, no meeting";
        h.icon = glyph::Video;
    } else {
        h.title = W(g.meeting_text.empty() ? std::string("Starting...") : g.meeting_text);
        h.hint = W(ui::hint_for(g.stopping ? std::string("leaving") : g.meeting_code, g.run_bot));
        h.icon = h.phase == ui::Phase::Waiting ? glyph::People : glyph::Sync;
    }
    return h;
}

std::wstring elapsed_text()
{
    if (!g.running) return L"\x2014";
    const ULONGLONG since = g.test_run ? g.started_at : g.live_since;
    if (!since) return L"\x2014";
    return W(ui::format_elapsed(static_cast<int64_t>(GetTickCount64() - since)));
}

std::wstring meeting_label()
{
    return g.test_run ? L"None (test pattern)" : W(ui::pretty_meeting_id(g.run_meeting));
}

void sync_tray()
{
    if (!g.hwnd) return;
    tray::View v;
    v.phase = phase();
    v.running = g.running;
    v.test_run = g.test_run;
    if (g.running) {
        const HeroView h = hero_view();
        v.status = W(g.meeting_text);
        v.title = h.title;
        v.name = h.name;
        v.initials = h.initials;
        if (v.phase == ui::Phase::Live)
            v.meta = L"Meeting " + meeting_label() + L" \x00B7 " + elapsed_text();
        else if (v.phase == ui::Phase::Test)
            v.meta = L"Test pattern \x00B7 " + elapsed_text();
        else
            v.meta = g.test_run ? L"Test pattern" : L"Meeting " + meeting_label();
    } else {
        const StatusCard s = status_card();
        v.status = g.end_code == "failed" ? s.title : L"Not running";
        v.title = s.title;
        v.meta = L"Click to open the window";
    }
    tray::update(v);
}

void refresh_status()
{
    // Sidebar status, the Meeting page and the tray (re-laid out when the hint strip comes or goes).
    if (g.page == P_MEETING && g.running && hero_view().hint != g.laid_hint) layout();
    InvalidateRect(g.hwnd, nullptr, FALSE);
    sync_tray();
}

void on_bot_line(const std::string &line)
{
    std::string key, code, text;
    if (parse_status_line(line, key, code, text)) {
        if (key == "meeting") {
            const bool changed = text != g.meeting_text;
            g.meeting_code = code;
            g.meeting_text = text;
            if (code == "live" && !g.live_since) {
                g.live_since = GetTickCount64();
                add_event(L"Recording permission granted: sending video");
            } else if (changed) {
                add_event(W(text));
            }
            if (code == "failed" && g.notified != text) {
                g.notified = text;
                tray::notify_error(W(text));
            }
        } else if (key == "speaker") {
            g.speaker_code = code;
            g.speaker_text = text;
            add_event(W(ui::showing_event(code, text)));
        }
        refresh_status();
        return;
    }
    // "12:00:00.000 ERROR text": remember the last error for the status.
    const size_t e = line.find(" ERROR ");
    if (e != std::string::npos && e < 14) g.last_error = trimmed(line.substr(e + 7));
    add_log(W(line));
}

// ---- running the bot ---------------------------------------------------------------

void reader_main(HANDLE out_r, HANDLE proc, HWND hwnd)
{
    std::string buf;
    char tmp[4096];
    auto flush_lines = [&](bool all) {
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            buf.erase(0, nl + 1);
            PostMessageW(hwnd, WM_APP_LINE, 0, reinterpret_cast<LPARAM>(new std::string(line)));
        }
        if (all && !buf.empty()) {
            PostMessageW(hwnd, WM_APP_LINE, 0, reinterpret_cast<LPARAM>(new std::string(buf)));
            buf.clear();
        }
    };
    // Poll instead of a blocking read: processes started by the Zoom SDK may
    // keep a copy of the pipe open after the bot itself has exited.
    for (;;) {
        DWORD avail = 0, got = 0;
        const BOOL ok = PeekNamedPipe(out_r, nullptr, 0, nullptr, &avail, nullptr);
        if (ok && avail > 0) {
            if (!ReadFile(out_r, tmp, std::min<DWORD>(avail, sizeof tmp), &got, nullptr) || got == 0) {
                WaitForSingleObject(proc, INFINITE);   // pipe broken: just wait for the exit
                break;
            }
            buf.append(tmp, got);
            flush_lines(false);
            continue;
        }
        if (WaitForSingleObject(proc, ok ? 50 : INFINITE) == WAIT_OBJECT_0) {
            while (PeekNamedPipe(out_r, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(out_r, tmp, std::min<DWORD>(avail, sizeof tmp), &got, nullptr) && got > 0)
                buf.append(tmp, got);
            break;
        }
    }
    flush_lines(true);
    DWORD code = 1;
    GetExitCodeProcess(proc, &code);
    CloseHandle(out_r);
    PostMessageW(hwnd, WM_APP_EXIT, static_cast<WPARAM>(code), 0);
}

// Returns 0, or the Windows error code if the bot couldn't be started.
DWORD launch(bool test)
{
    if (g.demo) return ERROR_ACCESS_DENIED;
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(sizeof exe / sizeof exe[0]));
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --from-window" + (test ? L" --test-pattern" : L"");

    SECURITY_ATTRIBUTES sa{static_cast<DWORD>(sizeof sa), nullptr, TRUE};
    HANDLE out_r = nullptr, out_w = nullptr, in_r = nullptr, in_w = nullptr;
    if (!CreatePipe(&out_r, &out_w, &sa, 0)) return GetLastError();
    if (!CreatePipe(&in_r, &in_w, &sa, 0)) {
        const DWORD e = GetLastError();
        CloseHandle(out_r);
        CloseHandle(out_w);
        return e;
    }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);   // our ends stay ours
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = out_w;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(exe, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    const DWORD err = ok ? 0 : GetLastError();
    CloseHandle(out_w);
    CloseHandle(in_r);
    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(in_w);
        return err;
    }
    CloseHandle(pi.hThread);
    g.proc = pi.hProcess;
    g.stdin_w = in_w;
    g.reader = std::thread(reader_main, out_r, pi.hProcess, g.hwnd);
    return 0;
}

void begin_run(bool test)
{
    g.running = true;
    g.test_run = test;
    g.stopping = false;
    g.killed = false;
    g.meeting_code = "starting";
    g.meeting_text = test ? "Starting the test pattern..." : "Starting...";
    g.speaker_code.clear();
    g.speaker_text.clear();
    g.last_error.clear();
    g.end_code.clear();
    g.end_text.clear();
    g.notified.clear();
    g.events.clear();
    g.started_at = GetTickCount64();
    g.live_since = 0;
    g.run_meeting = normalize_meeting_id(value("MEETING_ID"));
    g.run_ndi = value("NDI_NAME");
    g.run_bot = value("BOT_NAME");
    SetTimer(g.hwnd, TIMER_TICK, 1000, nullptr);
}

void start(bool test)
{
    if (g.running || g.demo) return;   // (screenshots never start the bot)
    close_drop();
    check_fields(!test);
    for (Field &f : g.fields) {
        if (f.error.empty() || (test && std::strcmp(f.def->key, "MEETING_ID") == 0)) continue;
        // Show the first problem: its page, its box, the message under its name.
        show_page(f.row->page);
        if (f.edit) SetFocus(f.edit);
        else if (f.ctl) SetFocus(f.ctl->hwnd);
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (value("IDLE") == "image") {
        fs::path p = fs::u8path(value("IDLE_IMAGE"));
        if (p.is_relative()) p = g.exe_dir / p;
        std::error_code ec;
        if (!fs::exists(p, ec) &&
            MessageBoxW(g.hwnd, (L"The idle picture wasn't found:\r\n" + p.wstring() +
                                 L"\r\n\r\nThe feed will show black instead. Continue?")
                                    .c_str(),
                        kAppTitle, MB_OKCANCEL | MB_ICONWARNING) != IDOK)
            return;
    }
    if (!save_now()) {
        MessageBoxW(g.hwnd, (g.save_error + L"\r\n\r\nThe bot reads its settings from that file.").c_str(), kAppTitle,
                    MB_OK | MB_ICONERROR);
        return;
    }
    if (!test && !can_join() && signin_offered()) {
        MessageBoxW(g.hwnd, L"Sign in with Zoom first: click Sign in with Zoom on the Meeting page.", kAppTitle,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (!test && !can_join()) {
        MessageBoxW(g.hwnd,
                    L"The Zoom SDK key and secret are missing.\r\n\r\nAdd ZOOM_SDK_CLIENT_ID and ZOOM_SDK_CLIENT_SECRET "
                    L"to the .env file next to the program (see .env.example), then join again.",
                    kAppTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    SetWindowTextW(g.log, L"");
    g.log_lines.clear();
    begin_run(test);
    g.page = P_MEETING;   // show what it's doing
    for (Ctl *k : g.nav) InvalidateRect(k->hwnd, nullptr, FALSE);
    add_event(W(g.meeting_text));
    if (const DWORD e = launch(test)) {
        g.running = false;
        KillTimer(g.hwnd, TIMER_TICK);
        g.end_code = "failed";
        g.end_text = L"Could not start the bot (Windows error " + std::to_wstring(e) + L")";
        tray::notify_error(g.end_text);
    }
    update_dependencies();
    layout();
    refresh_status();
    // Not on Leave: a held Enter or Space must never leave the meeting it just joined.
    SetFocus(g.nav[P_MEETING]->hwnd);
}

void stop()
{
    if (!g.running || g.stopping) return;
    if (g.demo) {   // screenshots: no real bot
        g.running = false;
        layout();
        refresh_status();
        if (g.closing) DestroyWindow(g.hwnd);
        return;
    }
    g.stopping = true;
    if (g.stdin_w) {
        DWORD n = 0;
        WriteFile(g.stdin_w, "stop\n", 5, &n, nullptr);
        CloseHandle(g.stdin_w);
        g.stdin_w = nullptr;
    }
    add_event(g.test_run ? L"Stopping the test pattern..." : L"Leaving the meeting...");
    SetTimer(g.hwnd, TIMER_KILL, 12000, nullptr);   // the bot gives Zoom ~4 s to confirm
    if (g.btn_leave) EnableWindow(g.btn_leave->hwnd, FALSE);
    refresh_status();
}

void on_bot_exit(DWORD code)
{
    KillTimer(g.hwnd, TIMER_KILL);
    KillTimer(g.hwnd, TIMER_TICK);
    if (g.reader.joinable()) g.reader.join();
    if (g.proc) CloseHandle(g.proc);
    if (g.stdin_w) CloseHandle(g.stdin_w);
    g.proc = g.stdin_w = nullptr;
    g.running = g.stopping = false;

    g.end_code.clear();
    g.end_text.clear();
    if (g.killed) {
        g.end_text = L"Stopped (the bot didn't leave in time and was ended)";
    } else if (g.meeting_code == "failed") {
        g.end_code = "failed";
        g.end_text = W(g.meeting_text);
    } else if (code != 0) {
        g.end_code = "failed";
        g.end_text = !g.last_error.empty() ? L"Stopped: " + W(g.last_error)
                                           : L"The bot stopped unexpectedly (exit code " + std::to_wstring(code) + L")";
    } else if (g.meeting_code == "ended" && !g.test_run) {
        g.end_text = W(g.meeting_text);   // "Left the meeting" / "The meeting ended"
    } else if (g.test_run) {
        g.end_text = L"Test pattern stopped";
    }
    if (g.end_code == "failed" && g.notified != U8(g.end_text)) tray::notify_error(g.end_text);
    add_event(g.end_text.empty() ? L"Stopped" : g.end_text);
    if (g.btn_leave) EnableWindow(g.btn_leave->hwnd, TRUE);
    update_dependencies();
    layout();
    refresh_status();
    if (g.closing) DestroyWindow(g.hwnd);
}

// ---- creating the controls ------------------------------------------------------------

void make_fonts()
{
    HFONT old_edit = g.edit_font, old_mono = g.mono_font;   // deleted once the controls use the new ones
    LOGFONTW lf{};
    lf.lfHeight = -S(14);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    g.edit_font = CreateFontIndirectW(&lf);
    LOGFONTW mo = lf;
    mo.lfHeight = -S(12);
    wcscpy_s(mo.lfFaceName, L"Consolas");
    g.mono_font = CreateFontIndirectW(&mo);

    HDC dc = GetDC(g.hwnd);
    HGDIOBJ old = SelectObject(dc, g.edit_font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(g.hwnd, dc);
    g.edit_h = static_cast<int>(tm.tmHeight);

    for (Field &f : g.fields)
        if (f.edit) {
            SendMessageW(f.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.edit_font), TRUE);
            SendMessageW(f.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        }
    if (g.log) SendMessageW(g.log, WM_SETFONT, reinterpret_cast<WPARAM>(g.mono_font), TRUE);
    for (HFONT f : {old_edit, old_mono})
        if (f) DeleteObject(f);
}

void load_icons()
{
    if (g.icon_side) DestroyIcon(g.icon_side);
    if (g.icon_about) DestroyIcon(g.icon_about);
    auto load = [](int px) {
        return static_cast<HICON>(
            LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, px, px, 0));
    };
    g.icon_side = load(S(32));
    g.icon_about = load(S(56));
}

void create_controls()
{
    // Created in tab order: the page's settings and buttons, then the sidebar.
    const auto &defs = settings_fields();
    g.fields.reserve(sizeof kRows / sizeof kRows[0]);   // (Ctl::field points into it)
    for (const RowDef &r : kRows) {
        const FieldDef *def = nullptr;
        for (const FieldDef &d : defs)
            if (std::strcmp(d.key, r.key) == 0) def = &d;
        if (!def) continue;
        Field f;
        f.def = def;
        f.row = &r;
        f.index = static_cast<int>(g.fields.size());
        g.fields.push_back(f);
    }
    for (Field &f : g.fields) {
        const int id = ID_FIELD + f.index;
        switch (f.def->kind) {
        case FieldKind::Check:
            f.ctl = make_ctl(Kind::Toggle, id, W(f.def->label), 0, Surface::Card);
            f.ctl->field = &f;
            break;
        case FieldKind::Choice:
            f.ctl = make_ctl(Kind::Drop, id, W(f.def->label), 0, Surface::Card);
            f.ctl->field = &f;
            break;
        default:
            f.edit = CreateWindowExW(0, WC_EDITW, L"",
                                     WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL |
                                         (f.def->kind == FieldKind::Password ? ES_PASSWORD : 0),
                                     0, 0, 10, 10, g.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
            if (f.def->kind == FieldKind::Password) SendMessageW(f.edit, EM_SETPASSWORDCHAR, 0x25CF, 0);
            SendMessageW(f.edit, EM_SETLIMITTEXT, 300, 0);
            if (f.def->kind == FieldKind::Password || f.def->kind == FieldKind::File) {
                f.extra = make_ctl(Kind::IconBtn, ID_EXTRA + f.index,
                                   f.def->kind == FieldKind::File ? L"Browse" : L"Show passcode",
                                   f.def->kind == FieldKind::File ? glyph::Folder : glyph::Eye, Surface::Field);
                f.extra->field = &f;
            }
            break;
        }
    }
    g.btn_test = make_button(ID_TEST, L"Send test pattern", 0, gfx::Btn::Secondary, Surface::Foot);
    g.btn_join = make_button(ID_START, L"Join meeting", glyph::Play, gfx::Btn::Primary, Surface::Foot);
    g.btn_leave = make_button(ID_LEAVE, L"Leave meeting", glyph::Stop, gfx::Btn::Danger, Surface::Card);
    g.link_logs = make_ctl(Kind::Link, ID_LOGS, L"Open log folder", 0, Surface::Bg);
    g.btn_log_copy = make_button(ID_COPY_LOG, L"Copy", glyph::Copy, gfx::Btn::Secondary, Surface::Bg);
    g.btn_log_open = make_button(ID_LOGS, L"Open log folder", glyph::Folder, gfx::Btn::Secondary, Surface::Bg);
    g.btn_folder = make_button(ID_OPEN_FOLDER, L"Open folder", 0, gfx::Btn::Secondary, Surface::Card);
    g.btn_signin = make_button(ID_SIGN_IN, L"Sign in with Zoom", 0, gfx::Btn::Primary, Surface::Card);
    g.log = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0,
                            10, 10, g.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_LOG_EDIT)),
                            GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g.log, EM_SETLIMITTEXT, 0, 0);
    for (int p = 0; p < P_COUNT; ++p) {
        g.nav[p] = make_ctl(Kind::Nav, ID_NAV + p, kPages[p].title, kPages[p].icon, Surface::Side);
        g.nav[p]->page = p;
    }
}

// ---- layout ------------------------------------------------------------------------

float unit_w(const Field &f) { return f.row->unit ? gfx::text_width(f.row->unit, gfx::ts(12)) + 8 : 0; }

void place_row(Field &f, const Rect &row, bool show)
{
    f.row_r = row;
    const float w = f.row->ctl_w > 0 ? f.row->ctl_w : 120.0f;
    f.box_r = xywh(row.right - 16 - w, row.top + (kRowH - kBoxH) / 2, w, kBoxH);
    if (f.edit) {
        const float extra = f.extra ? 30.0f : 0.0f;
        const float ew = w - 22 - unit_w(f) - extra;
        if (show) {
            const int x = S(f.box_r.left + 11), y = S(f.box_r.top) + (S(kBoxH) - g.edit_h) / 2;
            SetWindowPos(f.edit, nullptr, x, y, S(f.box_r.left + 11 + ew) - x, g.edit_h,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            put(f.edit, false);
        }
        if (f.extra) put(f.extra, show, xywh(f.box_r.right - 33, f.box_r.top + 5, 26, kBoxH - 10));
    }
    if (f.ctl) put(f.ctl, show, f.box_r);
}

void layout()
{
    close_drop();
    g.laid_hint.clear();
    Geo &G = g.geo;
    G = Geo{};
    // Sidebar.
    float y = 72;
    for (int p = 0; p < P_LOG; ++p, y += kNavH + 2) put(g.nav[p], true, xywh(kNavX, y, kNavW, kNavH));
    put(g.nav[P_ABOUT], true, xywh(kNavX, kH - 10 - kNavH, kNavW, kNavH));
    put(g.nav[P_LOG], true, xywh(kNavX, kH - 12 - 2 * kNavH, kNavW, kNavH));

    const bool run = g.running;
    std::vector<Field *> rows;
    for (Field &f : g.fields)
        if (f.row->page == g.page && !(g.page == P_MEETING && run)) rows.push_back(&f);
    for (Field &f : g.fields)
        if (std::find(rows.begin(), rows.end(), &f) == rows.end()) place_row(f, f.row_r, false);
    for (Ctl *k : {g.btn_join, g.btn_test, g.btn_leave, g.link_logs, g.btn_log_copy, g.btn_log_open, g.btn_folder,
                   g.btn_signin})
        put(k, false);
    // Sign in with Zoom / Sign out / Cancel, depending on the state.
    g.btn_signin->text = g.signing_in ? L"Cancel" : g.signed_in ? L"Sign out" : L"Sign in with Zoom";
    g.btn_signin->style = g.signing_in || g.signed_in ? gfx::Btn::Secondary : gfx::Btn::Primary;
    // One blue button at a time: Join meeting waits until the sign-in is done.
    g.btn_join->style = signin_offered() && !g.signed_in ? gfx::Btn::Secondary : gfx::Btn::Primary;
    put(g.log, false);

    float top = kCY;
    auto place_rows = [&](float t) {
        for (size_t i = 0; i < rows.size(); ++i) place_row(*rows[i], xywh(kCX, t + i * kRowH, kCW, kRowH), true);
        return t + rows.size() * kRowH;
    };
    switch (g.page) {
    case P_MEETING:
        if (!run) {
            const StatusCard s = status_card();
            const bool btn = signin_offered() && !g.signed_in;
            const float tw = kCW - 90 - (btn ? 184 : 0);
            const float th = gfx::text_height(s.title, gfx::ts(16, 600), tw), sh = gfx::text_height(s.sub, gfx::ts(12), tw);
            const float h = std::max(76.0f, th + sh + 34);
            G.status = xywh(kCX, top, kCW, h);
            if (btn) put(g.btn_signin, true, xywh(kCR - 20 - 168, top + (h - 34) / 2, 168, 34));
            top += h + 12;
            const float bottom = place_rows(top);
            G.foot = xywh(kCX, bottom, kCW, 64);
            G.form = D2D1::RectF(kCX, top, kCR, G.foot.bottom);
            put(g.btn_join, true, xywh(kCR - 16 - 168, G.foot.top + 15, 168, 34));
            put(g.btn_test, true, xywh(kCR - 16 - 168 - 10 - 160, G.foot.top + 15, 160, 34));
        } else {
            G.hero = xywh(kCX, top, kCW, 116);
            const HeroView hv = hero_view();
            g.laid_hint = hv.hint;
            float sy = G.hero.bottom;
            if (!hv.hint.empty()) {
                gfx::TextStyle t = gfx::ts(13);
                t.wrap = true;
                G.hint = xywh(kCX, sy, kCW, gfx::text_height(hv.hint, t, kCW - 76) + 20);
                sy = G.hint.bottom;
            }
            G.stats = xywh(kCX, sy, kCW, 62);
            g.btn_leave->text = g.test_run ? L"Stop test" : L"Leave meeting";
            put(g.btn_leave, true, xywh(kCR - 20 - 148, G.hero.top + (116 - 36) / 2, 148, 36));
            top = G.stats.bottom + 22;
            G.act_head = xywh(kCX, top, kCW, 24);
            const float lw = gfx::text_width(g.link_logs->text, gfx::ts(13)) + 4;
            put(g.link_logs, true, xywh(kCR - lw, top, lw, 24));
            top += 32;
            G.act = xywh(kCX, top, kCW, 5 * 26 + 18);
            G.lock = xywh(kCX + 2, G.act.bottom + 14, kCW, 20);
        }
        break;
    case P_LOG: {
        put(g.btn_log_open, true, xywh(kCR - 164, 22, 164, 32));
        put(g.btn_log_copy, true, xywh(kCR - 164 - 8 - 96, 22, 96, 32));
        G.logcard = D2D1::RectF(kCX, kCY, kCR, kH - 24);
        if (!g.log_lines.empty()) put(g.log, true, gfx::inset(G.logcard, 14, 12));
        break;
    }
    case P_ABOUT: {
        G.about = xywh(kCX, top, kCW, 100);
        top += 112;
        const float t2 = place_rows(top);
        G.sdk_row = xywh(kCX, t2, kCW, kRowH);
        G.file_row = xywh(kCX, t2 + kRowH, kCW, kRowH);
        G.card = D2D1::RectF(kCX, top, kCR, G.file_row.bottom);
        put(g.btn_folder, true, xywh(kCR - 16 - 130, G.file_row.top + (kRowH - kBoxH) / 2, 130, kBoxH));
        if (signin_offered() && !g.running)
            put(g.btn_signin, true, xywh(kCR - 16 - 168, G.sdk_row.top + (kRowH - kBoxH) / 2, 168, kBoxH));
        G.note = xywh(kCX + 2, G.card.bottom + 10, kCW, 20);
        break;
    }
    default: {
        if (run) {
            G.banner = xywh(kCX, top, kCW, 46);
            top += 58;
        }
        const float bottom = place_rows(top);
        G.card = D2D1::RectF(kCX, top, kCR, bottom);
        G.note = xywh(kCX + 2, bottom + 10, kCW, 20);
        break;
    }
    }
    // Keyboard focus must not stay on something that was just hidden.
    HWND f = GetFocus();
    if (f && IsChild(g.hwnd, f) && !IsWindowVisible(f)) {
        const Field *id = field("MEETING_ID");
        SetFocus(g.page == P_MEETING && !run && id ? id->edit : g.nav[g.page]->hwnd);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void show_page(Page p)
{
    if (p == g.page) return;
    const Page old = g.page;
    g.page = p;
    layout();
    for (Page q : {old, p}) InvalidateRect(g.nav[q]->hwnd, nullptr, FALSE);
}

// ---- painting ---------------------------------------------------------------------

void card(gfx::Canvas &c, const ui::Palette &p, const Rect &r)
{
    c.round(r, 6, p.card);
    c.outline(r, 6, p.card_line);
}

void paint_row(gfx::Canvas &c, const ui::Palette &p, const Field &f, bool first)
{
    const Rect &r = f.row_r;
    if (!first) c.fill(xywh(r.left + 1, r.top, gfx::width(r) - 2, 1), p.divider);
    const float a = f.enabled ? 1.0f : 0.45f;
    c.icon(f.row->icon, xywh(r.left + 18, r.top, 20, kRowH), 16, p.text, a);
    const float tl = r.left + 56, tr = f.box_r.left - 24, tw = tr - tl;
    const gfx::TextStyle t1 = gfx::ts(14);
    gfx::TextStyle t2 = gfx::ts(12);
    t2.wrap = true;
    t2.vcenter = false;
    const std::wstring desc = f.error.empty() ? f.row->desc : f.error;
    const float dh = std::min(34.0f, gfx::text_height(desc, t2, tw)), th = 20;
    const float y0 = r.top + (kRowH - th - dh) / 2 - 1;
    c.text(f.row->title, xywh(tl, y0, tw, th), t1, p.text, a);
    c.text(desc, xywh(tl, y0 + th, tw, dh + 2), t2, f.error.empty() ? p.sub : p.error_text, a);

    if (f.edit) {   // the box under the native edit
        const Rect &b = f.box_r;
        const bool focus = g.focus_field == &f && !field_locked(f) && f.enabled;
        const float ba = f.enabled && !field_locked(f) ? 1.0f : 0.6f;
        c.round(b, 4, p.field, ba);
        c.outline(b, 4, p.field_line, 1, ba);
        if (!f.error.empty()) c.fill(D2D1::RectF(b.left + 2, b.bottom - 2, b.right - 2, b.bottom), p.error_text);
        else if (focus) c.fill(D2D1::RectF(b.left + 2, b.bottom - 2, b.right - 2, b.bottom), p.accent);
        else c.fill(D2D1::RectF(b.left + 3, b.bottom - 1, b.right - 3, b.bottom), p.field_bottom, ba);
        if (f.row->unit) {
            const float uw = unit_w(f) - 8, ux = b.right - 11 - uw;
            c.text(f.row->unit, xywh(ux, b.top, uw, kBoxH - 1), gfx::ts(12, 400, gfx::Align::Right), p.sub, a);
        }
    }
}

void paint_rows(gfx::Canvas &c, const ui::Palette &p)
{
    bool first = true;
    for (const Field &f : g.fields) {
        if (f.row->page != g.page || (g.page == P_MEETING && g.running)) continue;
        paint_row(c, p, f, first);
        first = false;
    }
}

void paint_note(gfx::Canvas &c, const ui::Palette &p)
{
    const Rect &r = g.geo.note;
    if (!g.save_error.empty()) {
        c.icon(glyph::Error, xywh(r.left, r.top, 16, gfx::height(r)), 12, p.error_text);
        c.text(g.save_error, D2D1::RectF(r.left + 22, r.top, r.right, r.bottom), gfx::ts(12), p.error_text);
    } else if (!g.running) {
        c.icon(glyph::Check, xywh(r.left, r.top, 16, gfx::height(r)), 12, p.sub);
        c.text(L"Changes are saved automatically", D2D1::RectF(r.left + 22, r.top, r.right, r.bottom), gfx::ts(12), p.sub);
    }
}

void paint_status_card(gfx::Canvas &c, const ui::Palette &p)
{
    const Rect &r = g.geo.status;
    card(c, p, r);
    const StatusCard s = status_card();
    const float cy = r.top + gfx::height(r) / 2;
    c.circle(r.left + 38, cy, 20, s.bg);
    c.icon(s.icon, xywh(r.left + 18, cy - 20, 40, 40), 16, s.fg);
    const float tx = r.left + 72, tw = kCW - 90 - (signin_offered() && !g.signed_in ? 184 : 0);
    gfx::TextStyle t1 = gfx::ts(16, 600), t2 = gfx::ts(12);
    t1.wrap = t2.wrap = true;
    t1.vcenter = t2.vcenter = false;
    const float th = gfx::text_height(s.title, t1, tw), sh = gfx::text_height(s.sub, t2, tw);
    const float y0 = cy - (th + sh + 2) / 2;
    c.text(s.title, xywh(tx, y0, tw, th + 2), t1, p.text);
    c.text(s.sub, xywh(tx, y0 + th + 2, tw, sh + 2), t2, p.sub);
}

void paint_meeting_idle(gfx::Canvas &c, const ui::Palette &p)
{
    paint_status_card(c, p);
    const Geo &G = g.geo;
    card(c, p, G.form);
    paint_rows(c, p);
    // Footer strip (rounded at the bottom only).
    c.round(G.foot, 6, p.foot);
    c.fill(xywh(G.foot.left, G.foot.top, kCW, 8), p.foot);
    c.fill(xywh(G.foot.left + 1, G.foot.top, kCW - 2, 1), p.divider);
    c.outline(G.form, 6, p.card_line);
}

void paint_meeting_live(gfx::Canvas &c, const ui::Palette &p)
{
    const Geo &G = g.geo;
    card(c, p, D2D1::RectF(G.hero.left, G.hero.top, G.hero.right, G.stats.bottom));
    const HeroView h = hero_view();
    const float cy = G.hero.top + gfx::height(G.hero) / 2, ax = G.hero.left + 24 + 34;
    gfx::draw_avatar(c, p, ax, cy, 32, h.name, h.initials, h.icon, h.ring);
    const float tx = ax + 34 + 22, tr = G.hero.right - 20 - 148 - 20, tw = tr - tx;
    // Pill, headline (a name on one line, a status on up to two), small line: centred as a block.
    gfx::TextStyle big = gfx::ts(h.initials.empty() ? 20.0f : 22.0f, 600);
    big.font = gfx::Font::Display;
    big.vcenter = false;
    big.wrap = h.initials.empty();
    const float th = std::min(54.0f, big.wrap ? gfx::text_height(h.title, big, tw) : 30.0f);
    const float sh = h.sub.empty() ? 0.0f : 20.0f, block = 22 + 6 + th + sh;
    const float y0 = G.hero.top + (gfx::height(G.hero) - block) / 2;
    gfx::draw_pill(c, p, tx, y0, h.phase);
    c.text(h.title, D2D1::RectF(tx, y0 + 28, tr, y0 + 28 + th), big, p.text);
    if (sh > 0) c.text(h.sub, D2D1::RectF(tx, y0 + 28 + th, tr, y0 + 28 + th + sh), gfx::ts(12), p.sub);
    if (!h.hint.empty()) {   // what to do now, across the card
        const Rect &r = G.hint;
        uint32_t bg, fg, dot;
        gfx::pill_colors(p, h.phase, bg, fg, dot);
        c.fill(D2D1::RectF(r.left + 1, r.top, r.right - 1, r.bottom), bg, g.dark ? 0.55f : 0.6f);
        c.icon(glyph::Info, xywh(r.left + 20, r.top, 20, gfx::height(r)), 14, g.dark ? fg : p.text);
        gfx::TextStyle t = gfx::ts(13);
        t.wrap = true;
        c.text(h.hint, D2D1::RectF(r.left + 52, r.top, r.right - 24, r.bottom), t, p.text);
    }

    // Meeting / on air / NDI source.
    c.fill(xywh(G.stats.left + 1, G.stats.top, kCW - 2, 1), p.divider);
    const std::wstring keys[3] = {L"Meeting", g.test_run ? L"Running for" : L"On air", L"NDI source"};
    const std::wstring vals[3] = {meeting_label(), elapsed_text(), W(g.run_ndi)};
    const float cw = kCW / 3;
    for (int i = 0; i < 3; ++i) {
        const float x = G.stats.left + i * cw;
        if (i) c.fill(xywh(x, G.stats.top + 1, 1, gfx::height(G.stats) - 2), p.divider);
        c.text(keys[i], xywh(x + 18, G.stats.top + 10, cw - 30, 18), gfx::ts(12), p.sub);
        c.text(vals[i], xywh(x + 18, G.stats.top + 28, cw - 30, 22), gfx::ts(14, 600), p.text);
    }

    // Recent activity.
    c.text(L"Recent activity", G.act_head, gfx::ts(14, 600), p.text);
    card(c, p, G.act);
    const size_t n = std::min<size_t>(5, g.events.size());
    if (!n) c.text(L"Nothing yet", gfx::inset(G.act, 18, 12), gfx::ts(13), p.sub);
    for (size_t i = 0; i < n; ++i) {
        const Event &e = g.events[g.events.size() - n + i];
        const float y = G.act.top + 9 + i * 26;
        gfx::TextStyle mono = gfx::ts(12);
        mono.font = gfx::Font::Mono;
        c.text(e.time, xywh(G.act.left + 18, y, 70, 26), mono, p.sub);
        c.text(e.text, D2D1::RectF(G.act.left + 92, y, G.act.right - 16, y + 26), gfx::ts(13), p.text);
    }
    c.icon(glyph::Lock, xywh(G.lock.left, G.lock.top, 14, 20), 11, p.sub);
    c.text(g.test_run ? L"Settings are locked while the test pattern runs."
                      : L"Settings are locked while the bot is in a meeting.",
           D2D1::RectF(G.lock.left + 20, G.lock.top, G.lock.right, G.lock.bottom), gfx::ts(12), p.sub);
}

void paint_settings_page(gfx::Canvas &c, const ui::Palette &p)
{
    const Geo &G = g.geo;
    if (g.running) {
        c.round(G.banner, 6, p.info_bg);
        c.outline(G.banner, 6, p.info_line);
        c.icon(glyph::Lock, xywh(G.banner.left + 14, G.banner.top, 20, gfx::height(G.banner)), 14, p.accent);
        c.text(g.test_run ? L"Settings are locked while the test pattern runs. Stop it to change them."
                          : L"Settings are locked while the bot is in a meeting. Leave the meeting to change them.",
               D2D1::RectF(G.banner.left + 44, G.banner.top, G.banner.right - 14, G.banner.bottom), gfx::ts(13), p.text);
    }
    card(c, p, G.card);
    paint_rows(c, p);
    paint_note(c, p);
}

void paint_log_page(gfx::Canvas &c, const ui::Palette &p)
{
    card(c, p, g.geo.logcard);
    if (g.log_lines.empty())
        c.text(L"Nothing yet. The bot's messages show up here once it starts.", g.geo.logcard,
               gfx::ts(13, 400, gfx::Align::Center), p.sub);
}

void paint_about_page(gfx::Canvas &c, const ui::Palette &p)
{
    const Geo &G = g.geo;
    card(c, p, G.about);
    c.hicon(g.icon_about, xywh(G.about.left + 22, G.about.top + 22, 56, 56));
    gfx::TextStyle big = gfx::ts(20, 600);
    big.font = gfx::Font::Display;
    c.text(kAppTitle, xywh(G.about.left + 96, G.about.top + 18, 400, 28), big, p.text);
    c.text(std::wstring(L"Version ") + kVersion, xywh(G.about.left + 96, G.about.top + 46, 400, 18), gfx::ts(12), p.sub);
    c.text(L"Sends whoever is talking in a Zoom meeting to OBS as an NDI source.",
           xywh(G.about.left + 96, G.about.top + 66, kCW - 120, 20), gfx::ts(13), p.text);

    card(c, p, G.card);
    paint_rows(c, p);
    for (const Rect *rr : {&G.sdk_row, &G.file_row}) c.fill(xywh(rr->left + 1, rr->top, kCW - 2, 1), p.divider);
    const Rect &s = G.sdk_row;
    if (signin_offered()) {   // Zoom account (Sign in with Zoom)
        c.icon(glyph::Key, xywh(s.left + 18, s.top, 20, kRowH), 16, p.text);
        c.text(L"Zoom account", xywh(s.left + 56, s.top + 12, 300, 20), gfx::ts(14), p.text);
        const std::wstring sub = g.signing_in  ? L"Finish signing in in your browser"
                                 : g.signed_in ? L"Signed in with Zoom on this PC"
                                               : L"Not signed in";
        c.text(sub, xywh(s.left + 56, s.top + 32, kCW - 56 - 200, 18), gfx::ts(12), p.sub);
        if (g.running) {   // (the button is hidden while the bot runs)
            const std::wstring st = g.signed_in ? L"Signed in" : L"Not signed in";
            const float sw = gfx::text_width(st, gfx::ts(14, 600));
            c.text(st, xywh(s.right - 16 - sw, s.top, sw + 2, kRowH), gfx::ts(14, 600), p.text);
        }
    } else {
    // Zoom SDK key (read-only).
    c.icon(glyph::Permissions, xywh(s.left + 18, s.top, 20, kRowH), 16, p.text);
    c.text(L"Zoom SDK key", xywh(s.left + 56, s.top + 12, 300, 20), gfx::ts(14), p.text);
    c.text(L"ZOOM_SDK_CLIENT_ID and ZOOM_SDK_CLIENT_SECRET stay in .env", xywh(s.left + 56, s.top + 32, 380, 18),
           gfx::ts(12), p.sub);
    const std::wstring st = g.have_sdk_keys ? L"Found" : L"Missing";
    const uint32_t sc = g.have_sdk_keys ? p.green : p.red;
    const float sw = gfx::text_width(st, gfx::ts(14, 600));
    c.text(st, xywh(s.right - 16 - sw, s.top, sw + 2, kRowH), gfx::ts(14, 600), p.text);
    c.icon(g.have_sdk_keys ? glyph::Check : glyph::Warning, xywh(s.right - 16 - sw - 24, s.top, 18, kRowH), 13, sc);
    }
    // Settings file.
    const Rect &fr = G.file_row;
    c.icon(glyph::Document, xywh(fr.left + 18, fr.top, 20, kRowH), 16, p.text);
    c.text(L"Settings file", xywh(fr.left + 56, fr.top + 12, 300, 20), gfx::ts(14), p.text);
    c.text(g.env_path.wstring(), D2D1::RectF(fr.left + 56, fr.top + 32, fr.right - 16 - 130 - 24, fr.top + 50),
           gfx::ts(12), p.sub);
    paint_note(c, p);
}

void paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    gfx::Canvas c;
    if (!c.begin(dc, rc, g.dpi)) {
        EndPaint(hwnd, &ps);
        return;
    }
    const ui::Palette &p = pal();
    c.clear(p.bg);
    // Sidebar.
    if (p.side != p.bg) {
        c.fill(xywh(0, 0, kSideW, kH + 40), p.side);
        c.fill(xywh(kSideW - 1, 0, 1, kH + 40), p.card_line, 0.6f);
    }
    c.hicon(g.icon_side, xywh(18, 16, 32, 32));
    c.text(kAppTitle, xywh(60, 13, kSideW - 70, 20), gfx::ts(14, 600), p.text);
    const ui::Phase ph = phase();
    c.circle(64, 42, 4, gfx::dot_color(p, ph));
    c.text(W(ui::short_status(ph)), xywh(74, 32, kSideW - 84, 20), gfx::ts(12), p.sub);

    // Page title.
    gfx::TextStyle title = gfx::ts(28, 600);
    title.font = gfx::Font::Display;
    c.text(kPages[g.page].title, xywh(kCX, 16, kCW - 280, 44), title, p.text);

    switch (g.page) {
    case P_MEETING:
        if (g.running) paint_meeting_live(c, p);
        else paint_meeting_idle(c, p);
        break;
    case P_LOG: paint_log_page(c, p); break;
    case P_ABOUT: paint_about_page(c, p); break;
    default: paint_settings_page(c, p); break;
    }
    c.end();
    EndPaint(hwnd, &ps);
}

// ---- actions ---------------------------------------------------------------------------

void browse_picture(Field &f)
{
    wchar_t file[MAX_PATH * 2] = {};
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = g.hwnd;
    of.lpstrFilter = L"Pictures (*.png, *.jpg, *.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0All files\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = static_cast<DWORD>(sizeof file / sizeof file[0]);
    const std::wstring dir = g.exe_dir.wstring();
    of.lpstrInitialDir = dir.c_str();
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    fs::path p(file);
    // A picture in the program folder is saved by its name only.
    std::error_code ec;
    if (fs::equivalent(p.parent_path(), g.exe_dir, ec)) p = p.filename();
    SetWindowTextW(f.edit, p.wstring().c_str());
}

void open_folder(const fs::path &dir)
{
    std::error_code ec;
    fs::create_directories(dir, ec);
    ShellExecuteW(g.hwnd, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void copy_log()
{
    std::wstring all;
    for (const std::wstring &l : g.log_lines) all += l + L"\r\n";
    if (!OpenClipboard(g.hwnd)) return;
    EmptyClipboard();
    const size_t bytes = (all.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void *dst = GlobalLock(h)) {
            std::memcpy(dst, all.c_str(), bytes);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        } else {
            GlobalFree(h);
        }
    }
    CloseClipboard();
}

void signin_changed()
{
    sync_tray();
    layout();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Sign in with Zoom (in the browser, on a helper thread) / Cancel / Sign out.
void sign_in_click()
{
    if (g.demo) return;
    if (g.signing_in) {
        g.signin_cancel = true;   // the thread notices within a quarter second
        return;
    }
    if (g.signed_in) {
        if (MessageBoxW(g.hwnd,
                        L"Sign out of Zoom on this PC?\r\n\r\nYou'll need to sign in again to join meetings. To also "
                        L"remove the app from your Zoom account: Zoom App Marketplace \x203A Manage \x203A Added Apps.",
                        kAppTitle, MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return;
        sign_in::forget();
        g.signed_in = sign_in::is_signed_in(g.service);
        g.signin_error.clear();
        signin_changed();
        return;
    }
    g.signing_in = true;
    g.signin_cancel = false;
    g.signin_error.clear();
    signin_changed();
    const std::string service = g.service;
    const HWND hwnd = g.hwnd;
    std::thread([service, hwnd] {
        sign_in::Options opt;
        opt.cancel = &g.signin_cancel;
        std::string err;
        const bool ok = sign_in::sign_in(service, opt, err);
        auto *msg = new std::string(err);
        if (!PostMessageW(hwnd, WM_APP_SIGNIN, ok ? 1 : 0, reinterpret_cast<LPARAM>(msg))) delete msg;   // window gone
    }).detach();
}

void on_signin_done(bool ok, const std::string &err)
{
    g.signing_in = false;
    g.signed_in = sign_in::is_signed_in(g.service);
    g.signin_error = ok || g.signin_cancel ? std::wstring() : W(err);
    signin_changed();
    if (ok) {   // back from the browser
        ShowWindow(g.hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(g.hwnd);
    }
}

void click(Ctl &k)
{
    switch (k.kind) {
    case Kind::Nav: show_page(static_cast<Page>(k.page)); return;
    case Kind::Toggle:
        if (!k.field) return;
        k.field->on = !k.field->on;
        InvalidateRect(k.hwnd, nullptr, FALSE);
        field_changed(*k.field);
        return;
    case Kind::Drop:
        if (!k.field) return;
        if (g.drop && g.drop_field == k.field) close_drop();
        else open_drop(*k.field);
        return;
    case Kind::IconBtn:
        if (!k.field) return;
        if (k.field->def->kind == FieldKind::File) {
            browse_picture(*k.field);
        } else {
            k.field->show_pwd = !k.field->show_pwd;
            SendMessageW(k.field->edit, EM_SETPASSWORDCHAR, k.field->show_pwd ? 0 : 0x25CF, 0);
            InvalidateRect(k.field->edit, nullptr, TRUE);
            InvalidateRect(k.hwnd, nullptr, FALSE);
        }
        return;
    default: break;
    }
    switch (k.id) {
    case ID_START:
        if (g.running) stop();
        else start(false);
        break;
    case ID_LEAVE: stop(); break;
    case ID_TEST: start(true); break;
    case ID_LOGS: open_folder(g.exe_dir / "logs"); break;
    case ID_COPY_LOG: copy_log(); break;
    case ID_OPEN_FOLDER: open_folder(g.env_path.parent_path()); break;
    case ID_SIGN_IN: sign_in_click(); break;
    default: break;
    }
}

Ctl *ctl_of(HWND h)
{
    for (auto &k : g.ctls)
        if (k->hwnd == h) return k.get();
    return nullptr;
}

// ---- window size -----------------------------------------------------------------------

void fit_window(const RECT *suggested)
{
    RECT r{0, 0, S(kW), S(kH)};
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(g.hwnd, GWL_STYLE));
    using AdjustForDpi = BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static const auto adjust =
        reinterpret_cast<AdjustForDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (adjust) adjust(&r, style, FALSE, 0, static_cast<UINT>(g.dpi));
    else AdjustWindowRectEx(&r, style, FALSE, 0);
    const int w = static_cast<int>(r.right - r.left), h = static_cast<int>(r.bottom - r.top);
    int x, y;
    if (suggested) {
        x = static_cast<int>(suggested->left);
        y = static_cast<int>(suggested->top);
    } else {   // centre on the monitor's work area
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        x = static_cast<int>(mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2);
        y = static_cast<int>(mi.rcWork.top + std::max<LONG>(0, (mi.rcWork.bottom - mi.rcWork.top - h) / 2));
    }
    SetWindowPos(g.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

int window_dpi()
{
    using GetDpi = UINT(WINAPI *)(HWND);
    static const auto get = reinterpret_cast<GetDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (get) return static_cast<int>(get(g.hwnd));
    HDC dc = GetDC(nullptr);
    const int d = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    return d;
}

void demo_next();

// ---- window procedure ----------------------------------------------------------------

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT tray_result = 0;
    if (tray::handle(hwnd, msg, wp, lp, tray_result)) return tray_result;
    switch (msg) {
    case WM_PAINT: paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        HWND ctl = reinterpret_cast<HWND>(lp);
        const ui::Palette &p = pal();
        if (ctl == g.log) {
            SetTextColor(dc, cref(p.text));
            SetBkColor(dc, cref(p.card));
            return reinterpret_cast<LRESULT>(g.br_card);
        }
        bool editable = true;
        for (const Field &f : g.fields)
            if (f.edit == ctl) editable = f.enabled && !field_locked(f);
        SetTextColor(dc, cref(editable ? p.text : p.sub));
        SetBkColor(dc, cref(p.field));
        return reinterpret_cast<LRESULT>(g.br_field);
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id == tray::CMD_OPEN || id == tray::CMD_EXIT) {
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
            if (id == tray::CMD_EXIT) PostMessageW(hwnd, WM_CLOSE, 0, 0);   // same questions as closing the window
            return 0;
        }
        if (id == tray::CMD_STOP) {
            stop();
            return 0;
        }
        if (id == IDOK) {   // Enter
            if (g.drop) {
                choose_drop(g.drop_hot);
                return 0;
            }
            if (Ctl *k = ctl_of(GetFocus())) {
                if (k->id != ID_LEAVE && !(k->id == ID_START && g.running)) click(*k);   // Enter never leaves
                return 0;
            }
            if (g.page == P_MEETING && !g.running) start(false);   // Enter never leaves the meeting
            return 0;
        }
        if (id == IDCANCEL) {
            close_drop();
            return 0;
        }
        // Buttons pressed by test scripts: PostMessage(WM_COMMAND, MAKEWPARAM(id, BN_CLICKED)), whatever page shows.
        if (code == BN_CLICKED && !lp) {
            switch (id) {
            case ID_START: if (!g.running) start(false); return 0;
            case ID_TEST: if (!g.running) start(true); return 0;
            case ID_LEAVE: stop(); return 0;
            default: break;
            }
        }
        if (id >= ID_FIELD && id < ID_FIELD + static_cast<int>(g.fields.size())) {
            Field &f = g.fields[static_cast<size_t>(id - ID_FIELD)];
            if (f.edit && reinterpret_cast<HWND>(lp) == f.edit) {
                if (code == EN_CHANGE) field_changed(f);
                if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                    g.focus_field = code == EN_SETFOCUS ? &f : (g.focus_field == &f ? nullptr : g.focus_field);
                    invalidate(f.box_r);
                    if (code == EN_KILLFOCUS && g.dirty) save_now();
                }
            }
        }
        return 0;
    }
    case WM_APP_LINE: {
        std::unique_ptr<std::string> line(reinterpret_cast<std::string *>(lp));
        if (!g.closing || g.running) on_bot_line(*line);
        return 0;
    }
    case WM_APP_EXIT: on_bot_exit(static_cast<DWORD>(wp)); return 0;
    case WM_APP_SIGNIN: {
        std::unique_ptr<std::string> err(reinterpret_cast<std::string *>(lp));
        if (!g.closing) on_signin_done(wp != 0, *err);
        return 0;
    }
    case WM_NEXTDLGCTL: {   // Tab out of the multi-line log box
        HWND to = LOWORD(lp) ? reinterpret_cast<HWND>(wp) : GetNextDlgTabItem(hwnd, GetFocus(), wp != 0);
        if (to) SetFocus(to);
        return 0;
    }
    case WM_QUERYENDSESSION:
        if (g.dirty) save_now();
        return TRUE;
    case WM_ENDSESSION:
        if (wp && g.dirty) save_now();
        return 0;
    case WM_TIMER:
        if (wp == TIMER_KILL && g.running && g.proc) {
            KillTimer(hwnd, TIMER_KILL);
            add_log(L"The bot didn't stop in time; ending it.");
            g.killed = true;
            TerminateProcess(g.proc, 1);
        } else if (wp == TIMER_SAVE) {
            save_now();
        } else if (wp == TIMER_TICK) {
            if (g.page == P_MEETING && g.running) invalidate(g.geo.stats);
            sync_tray();
        } else if (wp == TIMER_DEMO) {
            demo_next();
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) close_drop();
        break;
    case WM_MOVING:
    case WM_SYSCOMMAND: close_drop(); break;
    case WM_SETTINGCHANGE:
        if (lp && std::wcscmp(reinterpret_cast<const wchar_t *>(lp), L"ImmersiveColorSet") == 0 &&
            g.theme == ui::Theme::System)
            apply_theme();
        break;
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        make_fonts();
        load_icons();
        fit_window(reinterpret_cast<const RECT *>(lp));
        layout();
        return 0;
    }
    case WM_CLOSE:
        close_drop();
        if (g.running) {
            if (MessageBoxW(hwnd, g.test_run ? L"Stop the test pattern and close?" : L"Leave the meeting and close?",
                            kAppTitle, MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            if (!g.running) {   // it stopped while the question was open
                DestroyWindow(hwnd);
                return 0;
            }
            g.closing = true;
            stop();
            return 0;   // closes once the bot has exited
        }
        if (g.dirty && !save_now() &&
            MessageBoxW(hwnd, (g.save_error + L"\r\n\r\nClose without saving?").c_str(), kAppTitle,
                        MB_YESNO | MB_ICONWARNING) != IDYES)
            return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g.signin_cancel = true;   // a sign-in still open in the browser is abandoned
        tray::destroy();
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

constexpr const wchar_t *kClass = L"SimpleSpeakerFeed.Settings";

// ---- development screenshots ------------------------------------------------------------
// ZSN_UI_SHOTS=<folder>: shows each page and state in both themes with made-up
// data, saves a .bmp of each into the folder, and exits. Starts no bot and
// saves nothing.

bool save_bmp(const fs::path &file, const RECT &screen)
{
    const int w = static_cast<int>(screen.right - screen.left), h = static_cast<int>(screen.bottom - screen.top);
    if (w <= 0 || h <= 0) return false;
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
    HBITMAP bmp = CreateCompatibleBitmap(sdc, w, h);
    HGDIOBJ old = SelectObject(mdc, bmp);
    BitBlt(mdc, 0, 0, w, h, sdc, static_cast<int>(screen.left), static_cast<int>(screen.top), SRCCOPY | CAPTUREBLT);
    SelectObject(mdc, old);
    BITMAPINFOHEADER bi{};
    bi.biSize = sizeof bi;
    bi.biWidth = w;
    bi.biHeight = h;
    bi.biPlanes = 1;
    bi.biBitCount = 24;
    const int stride = (w * 3 + 3) & ~3;
    std::vector<unsigned char> px(static_cast<size_t>(stride) * static_cast<size_t>(h));
    GetDIBits(mdc, bmp, 0, static_cast<UINT>(h), px.data(), reinterpret_cast<BITMAPINFO *>(&bi), DIB_RGB_COLORS);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(nullptr, sdc);
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof bi;
    fh.bfSize = fh.bfOffBits + static_cast<DWORD>(px.size());
    std::ofstream f(file, std::ios::binary);
    f.write(reinterpret_cast<const char *>(&fh), sizeof fh);
    f.write(reinterpret_cast<const char *>(&bi), sizeof bi);
    f.write(reinterpret_cast<const char *>(px.data()), static_cast<std::streamsize>(px.size()));
    return static_cast<bool>(f);
}

struct DemoStep {
    const char *name;
    Page page;
    const char *state;   // idle, failed, nokeys, starting, waiting, live, card, nobody, test
    const char *extra;   // drop = an open drop-down, tray = the tray pop-up, error = a bad value, image, chat, log
};
const DemoStep kDemo[] = {
    {"meeting-ready", P_MEETING, "idle", ""},       {"meeting-failed", P_MEETING, "failed", ""},
    {"meeting-nokeys", P_MEETING, "nokeys", ""},    {"meeting-starting", P_MEETING, "starting", ""},
    {"meeting-waiting", P_MEETING, "waiting", ""},  {"meeting-live", P_MEETING, "live", ""},
    {"meeting-card", P_MEETING, "card", ""},        {"meeting-nobody", P_MEETING, "nobody", ""},
    {"meeting-test", P_MEETING, "test", ""},        {"output", P_OUTPUT, "idle", ""},
    {"switching", P_SWITCH, "idle", "error"},       {"switching-drop", P_SWITCH, "idle", "drop"},
    {"switching-locked", P_SWITCH, "live", ""},     {"idle-picture", P_IDLE, "idle", "image"},
    {"chat", P_CHAT, "idle", "chat"},               {"log", P_LOG, "live", "log"},
    {"about", P_ABOUT, "idle", ""},                 {"tray-live", P_MEETING, "live", "tray"},
    {"tray-idle", P_MEETING, "idle", "tray"},       {"tray-error", P_MEETING, "failed", "trayerr"},
    {"meeting-signin", P_MEETING, "signin", ""},    {"meeting-signin-wait", P_MEETING, "signing", ""},
    {"meeting-signedin", P_MEETING, "signedin", ""}, {"about-signin", P_ABOUT, "signin", ""},
    {"about-signedin", P_ABOUT, "signedin", ""},    {"meeting-waiting-user", P_MEETING, "waituser", ""},
};
constexpr int kDemoCount = static_cast<int>(sizeof kDemo / sizeof kDemo[0]);

void demo_apply(const DemoStep &s, bool dark)
{
    close_drop();
    const std::string ex = s.extra, st = s.state;
    g.theme = dark ? ui::Theme::Dark : ui::Theme::Light;
    apply_theme();
    g.loading = true;
    set_value(*field("MEETING_ID"), "812 3456 7890");
    set_value(*field("MEETING_PASSCODE"), "246810");
    set_value(*field("SWITCH_DELAY_MS"), ex == "error" ? "60000" : "600");
    set_value(*field("IDLE"), ex == "image" ? "image" : "hold");
    set_value(*field("CHAT"), ex == "chat" ? "source" : "off");
    set_value(*field("THEME"), dark ? "dark" : "light");
    g.loading = false;

    const bool account = st == "signin" || st == "signing" || st == "signedin" || st == "waituser";
    g.have_sdk_keys = st != "nokeys" && !account;
    g.service = account ? "https://sign-in.example.workers.dev" : "";
    g.signed_in = st == "signedin" || st == "waituser";
    g.signing_in = st == "signing";
    g.signin_error.clear();
    g.running = !(st == "idle" || st == "failed" || st == "nokeys" || st == "signin" || st == "signing" ||
                  st == "signedin");
    g.test_run = st == "test";
    g.stopping = false;
    g.end_code = st == "failed" ? "failed" : "";
    g.end_text = st == "failed" ? L"Could not join: the meeting is on another Zoom account (code 63)" : L"";
    g.run_meeting = "81234567890";
    g.run_ndi = "ZOOM ACTIVE SPEAKER";
    g.run_bot = "SimpleSpeaker Feed";
    g.started_at = GetTickCount64() - 2531000;
    g.live_since = g.started_at + 26000;
    g.meeting_code = st == "starting"   ? "joining"
                     : st == "waiting"  ? "waiting_permission"
                     : st == "waituser" ? "waiting_user"
                     : st == "test"     ? "test"
                                        : "live";
    g.meeting_text = st == "starting"   ? "Joining meeting 812 3456 7890..."
                     : st == "waiting"  ? "Waiting for the host to allow recording"
                     : st == "waituser" ? "Waiting for you to join the meeting in Zoom"
                                       : "In meeting 812 3456 7890";
    g.speaker_code = st == "card" ? "card" : st == "nobody" ? "hold" : st == "test" ? "test" : "video";
    g.speaker_text = st == "card" ? "Sam Lee" : st == "nobody" ? "Keeping the last picture" : "Jane Doe";
    update_dependencies();
    check_fields(false);
    g.events.clear();
    const wchar_t *ev[][2] = {{L"09:59:41", L"Joined meeting 812 3456 7890"},
                              {L"10:00:07", L"Recording permission granted: sending video"},
                              {L"10:41:20", L"Showing Sam Lee (profile picture)"},
                              {L"10:41:52", L"Showing Jane Doe"}};
    for (auto &e : ev) g.events.push_back({e[0], e[1]});
    if (ex == "log" && g.log_lines.empty()) {
        const wchar_t *lines[] = {
            L"09:59:38.120 INFO  SimpleSpeakerFeed 1.0.0 starting (meeting 81234567890)",
            L"09:59:38.402 INFO  NDI source \"ZOOM ACTIVE SPEAKER\" ready (1280x720, audio on)",
            L"09:59:39.015 INFO  Zoom SDK signed in",
            L"09:59:41.877 INFO  Joined the meeting as \"SimpleSpeaker Feed\"",
            L"09:59:42.010 INFO  Asking the host for permission to record",
            L"10:00:07.334 INFO  Recording permission OK: subscribing to video and audio",
            L"10:41:20.512 INFO  Showing Sam Lee (camera off: profile picture)",
            L"10:41:52.208 INFO  Showing Jane Doe"};
        for (const wchar_t *l : lines) add_log(l);
    }
    g.page = s.page;
    layout();
    for (Ctl *k : g.nav) InvalidateRect(k->hwnd, nullptr, FALSE);
    if (ex == "drop") open_drop(*field("NO_CAMERA"));
    sync_tray();
    if (ex == "tray") {
        RECT wr;
        GetWindowRect(g.hwnd, &wr);
        if (HWND pop = tray::show_popup_at(POINT{wr.right + S(200), wr.bottom - S(40)}))
            RedrawWindow(pop, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    }
    if (ex == "trayerr") tray::notify_error(g.end_text);   // the error pop-up, as after a failed join
    RedrawWindow(g.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
}

void demo_shoot(const DemoStep &s, bool dark)
{
    const std::wstring name = std::to_wstring(g.demo_step / 2 + 10) + L"-" + W(s.name) + (dark ? L"-dark" : L"-light");
    if (std::string(s.extra).compare(0, 4, "tray") == 0) {
        HWND pop = FindWindowW(L"SimpleSpeakerFeed.TrayStatus", nullptr);
        RECT pr{};
        if (pop && SUCCEEDED(DwmGetWindowAttribute(pop, DWMWA_EXTENDED_FRAME_BOUNDS, &pr, sizeof pr)))
            save_bmp(g.demo_dir / (name + L".bmp"), pr);
        if (pop) ShowWindow(pop, SW_HIDE);
        return;
    }
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(g.hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect(g.hwnd, &r);
    if (g.drop) {   // include the open list
        RECT dr;
        GetWindowRect(g.drop, &dr);
        r.bottom = std::max(r.bottom, dr.bottom + 4);
    }
    save_bmp(g.demo_dir / (name + L".bmp"), r);
}

// Each step is applied, given a timer tick to paint, then captured; light, then dark.
bool g_demo_shoot_next = false;
void demo_next()
{
    if (g_demo_shoot_next) {
        if (std::string(kDemo[g.demo_step / 2].extra).compare(0, 4, "tray") != 0) SetForegroundWindow(g.hwnd);
        demo_shoot(kDemo[g.demo_step / 2], g.demo_step % 2 == 1);
        g_demo_shoot_next = false;
        ++g.demo_step;
        return;
    }
    if (g.demo_step >= kDemoCount * 2) {
        KillTimer(g.hwnd, TIMER_DEMO);
        close_drop();
        g.running = false;
        g.dirty = false;
        DestroyWindow(g.hwnd);
        return;
    }
    demo_apply(kDemo[g.demo_step / 2], g.demo_step % 2 == 1);
    g_demo_shoot_next = true;
}

} // namespace

bool relaunch_without_console()
{
    DWORD pids[4] = {};
    if (GetConsoleProcessList(pids, 4) != 1) return false;   // a terminal shares the console: stay in it
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(sizeof exe / sizeof exe[0]));
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --window";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int run_settings_window(const std::string &exe_dir_utf8)
{
    wchar_t shots[MAX_PATH * 2] = {};
    g.demo = GetEnvironmentVariableW(L"ZSN_UI_SHOTS", shots, MAX_PATH * 2) > 0;

    // Only one settings window: bring the open one to the front instead.
    HANDLE one = g.demo ? nullptr : CreateMutexW(nullptr, FALSE, L"Local\\SimpleSpeakerFeed.SettingsWindow");
    if (one && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }

    // Sharp text on high-DPI screens (per-monitor v2, Windows 10 1703+).
    using SetCtx = BOOL(WINAPI *)(HANDLE);
    if (auto set = reinterpret_cast<SetCtx>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")))
        set(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
    else
        SetProcessDPIAware();

    INITCOMMONCONTROLSEX icc{static_cast<DWORD>(sizeof icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    if (!gfx::init()) {
        MessageBoxW(nullptr, L"Direct2D isn't available on this PC, so the window can't be drawn.\r\n\r\n"
                             L"Run SimpleSpeakerFeed.exe <meeting id> [passcode] from a command prompt instead.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    g.exe_dir = fs::u8path(exe_dir_utf8);
    if (g.demo) {
        g.demo_dir = fs::path(shots);
        std::error_code dec;
        fs::create_directories(g.demo_dir, dec);
    }
    // Same .env the bot reads: next to the exe, else in the current folder.
    std::error_code ec;
    g.env_path = g.exe_dir / ".env";
    if (!fs::exists(g.env_path, ec) && fs::exists(fs::current_path(ec) / ".env", ec))
        g.env_path = fs::current_path(ec) / ".env";

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                             GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    RegisterClassExW(&wc);

    WNDCLASSEXW cc{};
    cc.cbSize = sizeof cc;
    cc.lpfnWndProc = ctl_proc;
    cc.hInstance = inst;
    cc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cc.lpszClassName = kCtlClass;
    RegisterClassExW(&cc);

    WNDCLASSEXW dc{};
    dc.cbSize = sizeof dc;
    dc.style = CS_DROPSHADOW;
    dc.lpfnWndProc = drop_proc;
    dc.hInstance = inst;
    dc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dc.lpszClassName = kDropClass;
    RegisterClassExW(&dc);

    g.hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClass, kAppTitle,
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT,
                             CW_USEDEFAULT, 860, 680, nullptr, nullptr, inst, nullptr);
    if (!g.hwnd) return 1;
    tray::create(g.hwnd);
    g.dpi = window_dpi();
    create_controls();
    make_fonts();
    load_icons();
    load_form();
    apply_theme();
    fit_window(nullptr);
    layout();
    sync_tray();
    ShowWindow(g.hwnd, SW_SHOWNORMAL);
    UpdateWindow(g.hwnd);
    SetFocus(field("MEETING_ID")->edit);
    if (g.demo) {
        SetWindowPos(g.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);   // nothing may cover it in the shots
        SetTimer(g.hwnd, TIMER_DEMO, 700, nullptr);
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && (m.wParam == VK_TAB || m.wParam == VK_UP || m.wParam == VK_DOWN) && !g.kb) {
            g.kb = true;   // show focus rings from now on
            if (Ctl *k = ctl_of(GetFocus())) InvalidateRect(k->hwnd, nullptr, FALSE);
        }
        if ((m.message == WM_LBUTTONDOWN || m.message == WM_RBUTTONDOWN) && g.kb) {
            g.kb = false;
            if (Ctl *k = ctl_of(GetFocus())) InvalidateRect(k->hwnd, nullptr, FALSE);
        }
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE && m.hwnd == g.log) continue;   // (it posts WM_CLOSE)
        if (IsDialogMessageW(g.hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g.running && g.proc) {   // (not reachable today: closing waits for the bot)
        if (g.stdin_w) CloseHandle(g.stdin_w);
        if (WaitForSingleObject(g.proc, 8000) != WAIT_OBJECT_0) TerminateProcess(g.proc, 1);
    }
    if (g.demo) std::ofstream(g.demo_dir / "demo.log", std::ios::app) << "message loop ended\n";
    if (g.reader.joinable()) g.reader.join();
    for (HFONT f : {g.edit_font, g.mono_font})
        if (f) DeleteObject(f);
    for (HBRUSH b : {g.br_field, g.br_card})
        if (b) DeleteObject(b);
    gfx::shutdown();
    if (g.demo) std::ofstream(g.demo_dir / "demo.log", std::ios::app) << "cleaned up, returning\n";
    if (one) CloseHandle(one);
    return 0;
}

#endif
