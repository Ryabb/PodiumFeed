// Tray icon and status pop-up (Win32). See tray.h.
#include "tray.h"

#if defined(_WIN32)

#include "app_resource.h"
#include "ui_gfx.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

namespace tray {
namespace {

constexpr UINT WM_TRAY = WM_APP + 40;   // the icon's callback message
constexpr UINT kIconId = 1;
constexpr const wchar_t *kPopupClass = L"SimpleSpeakerFeed.TrayStatus";
constexpr const wchar_t *kAppName = L"SimpleSpeaker Feed";
constexpr UINT_PTR kAlertTimer = 1;
constexpr UINT kAlertMs = 15000;   // an error pop-up hides itself after this

enum Kind { IDLE, WAIT, LIVE, FAILED, KINDS };
const int kIconRes[KINDS] = {IDI_TRAY_IDLE, IDI_TRAY_WAIT, IDI_TRAY_LIVE, IDI_TRAY_ERROR};

struct State {
    HWND owner = nullptr, popup = nullptr;
    UINT taskbar_created = 0;
    bool added = false;
    HICON icons[KINDS] = {};
    HICON small_app = nullptr;   // app icon in the pop-up header
    int small_px = 0;

    Kind kind = IDLE;
    View view;
    bool dark = false;

    ULONGLONG popup_hidden_at = 0, dblclick_at = 0;
    bool popup_open = false;   // the hover tooltip is off while the pop-up shows
    bool alert = false;        // shown by notify_error(): not focused, hides itself
    POINT anchor{};
    int dpi = 96;
    float body_h = 116;        // height above the button strip (taller for long error texts)
    int hot = 0;               // 1 = Open button, 2 = Leave button
    bool tracking = false;
};
State t;

Kind kind_for(ui::Phase p)
{
    switch (p) {
    case ui::Phase::Live:
    case ui::Phase::Test: return LIVE;
    case ui::Phase::Failed: return FAILED;
    case ui::Phase::Idle: return IDLE;
    default: return WAIT;
    }
}

HICON load_icon(int id, int w, int h)
{
    return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), IMAGE_ICON, w, h, 0));
}

HICON load_small(int id)
{
    HICON h = nullptr;   // the size the shell wants for tray icons at this DPI
    if (SUCCEEDED(LoadIconMetric(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), LIM_SMALL, &h)) && h) return h;
    return load_icon(id, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
}

NOTIFYICONDATAW base()
{
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = t.owner;
    n.uID = kIconId;
    return n;
}

void copy_text(wchar_t *dst, size_t cap, const std::wstring &src)
{
    std::wstring s = src.size() < cap ? src : src.substr(0, cap - 2) + L"\x2026";
    wcsncpy_s(dst, cap, s.c_str(), _TRUNCATE);
}

std::wstring tip_text()
{
    std::wstring s = std::wstring(kAppName) + L"\n" + t.view.status;
    if (t.view.running && t.view.phase == ui::Phase::Live && !t.view.title.empty()) s += L"\nShowing: " + t.view.title;
    return s;
}

void add_icon()
{
    NOTIFYICONDATAW n = base();
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = t.icons[t.kind];
    copy_text(n.szTip, sizeof n.szTip / sizeof n.szTip[0], tip_text());
    t.added = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
    if (t.added) {
        n.uVersion = NOTIFYICON_VERSION_4;   // NIN_SELECT / WM_CONTEXTMENU, icon id in HIWORD(lParam)
        Shell_NotifyIconW(NIM_SETVERSION, &n);
    }
}

void modify_icon()
{
    if (!t.owner) return;
    if (!t.added) {
        add_icon();
        return;
    }
    NOTIFYICONDATAW n = base();
    n.uFlags = NIF_ICON | NIF_TIP | (t.popup_open ? 0u : static_cast<UINT>(NIF_SHOWTIP));
    n.hIcon = t.icons[t.kind];
    copy_text(n.szTip, sizeof n.szTip / sizeof n.szTip[0], tip_text());
    if (!Shell_NotifyIconW(NIM_MODIFY, &n)) {   // Explorer lost it: add it again
        t.added = false;
        add_icon();
    }
}

// ---- status pop-up ------------------------------------------------------------
// Layout in 96-dpi units.
constexpr float kPopW = 340, kFootH = 52, kTextX = 76;

int monitor_dpi(HMONITOR mon)
{
    using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
    static HMODULE shcore = LoadLibraryW(L"shcore.dll");
    static const auto get =
        shcore ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")) : nullptr;
    UINT x = 96, y = 96;
    if (get && SUCCEEDED(get(mon, 0 /* MDT_EFFECTIVE_DPI */, &x, &y))) return static_cast<int>(x);
    HDC dc = GetDC(nullptr);
    const int d = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    return d;
}

void load_header_icon(int dpi)
{
    const int px = MulDiv(16, dpi, 96);
    if (px == t.small_px && t.small_app) return;
    if (t.small_app) DestroyIcon(t.small_app);
    t.small_app = load_icon(IDI_APP, px, px);
    t.small_px = px;
}

std::wstring headline() { return t.view.title.empty() ? t.view.status : t.view.title; }

gfx::TextStyle headline_style()
{
    gfx::TextStyle s = gfx::ts(16, 600);
    s.wrap = true;   // long error texts wrap (up to three lines)
    s.vcenter = false;
    return s;
}

float headline_h() { return std::min(66.0f, gfx::text_height(headline(), headline_style(), kPopW - kTextX - 14)); }

float body_height() { return 44 + std::max(56.0f, headline_h() + 22) + 16; }

bool has_leave() { return t.view.running; }

gfx::Rect open_rect()
{
    const float right = kPopW - 14 - (has_leave() ? 138 + 8 : 0);
    return gfx::xywh(right - 84, t.body_h + (kFootH - 32) / 2, 84, 32);
}

gfx::Rect leave_rect() { return gfx::xywh(kPopW - 14 - 138, t.body_h + (kFootH - 32) / 2, 138, 32); }

void apply_frame_colors()
{
    if (!t.popup) return;
    using SetAttr = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    static HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    static const auto set = dwm ? reinterpret_cast<SetAttr>(GetProcAddress(dwm, "DwmSetWindowAttribute")) : nullptr;
    if (!set) return;
    const int round = 2;   // DWMWCP_ROUND: rounded corners like the system flyouts (Windows 11)
    set(t.popup, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
    const uint32_t c = ui::palette(t.dark).card_line;
    const COLORREF border = RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
    set(t.popup, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof border);
}

void paint_popup(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    gfx::Canvas c;
    if (!c.begin(wdc, rc, t.dpi)) {
        EndPaint(hwnd, &ps);
        return;
    }
    const ui::Palette &p = ui::palette(t.dark);
    const View &v = t.view;
    c.clear(p.card);

    // Header: app icon + name, status pill on the right.
    load_header_icon(t.dpi);
    c.hicon(t.small_app, gfx::xywh(14, 14, 16, 16));
    c.text(kAppName, gfx::xywh(38, 12, 180, 20), gfx::ts(12), p.sub);
    if (v.phase != ui::Phase::Idle) {
        std::wstring label;
        for (const char *q = ui::pill_text(v.phase); *q; ++q) label += static_cast<wchar_t>(*q);
        const float pw = gfx::text_width(label, gfx::ts(10, 700)) + 30;
        gfx::draw_pill(c, p, kPopW - 14 - pw, 11, v.phase, 10);
    }

    // Body: avatar, headline (who the feed shows, or the status / error) and one small line.
    const float top = 44, bottom = t.body_h - 16, cy = (top + bottom) / 2;
    const wchar_t sym = v.phase == ui::Phase::Failed ? gfx::glyph::Error
                        : v.phase == ui::Phase::Idle || v.phase == ui::Phase::Test ? gfx::glyph::Video
                                                                                   : gfx::glyph::Sync;
    gfx::draw_avatar(c, p, 14 + 24, cy, 24, v.name, v.initials, sym, 0);
    const float th = headline_h(), y = cy - (th + 22) / 2;
    c.text(headline(), gfx::xywh(kTextX, y, kPopW - kTextX - 14, th + 2), headline_style(), p.text);
    c.text(v.meta, gfx::xywh(kTextX, y + th + 2, kPopW - kTextX - 14, 20), gfx::ts(12), p.sub);

    // Footer strip with the buttons.
    c.fill(gfx::xywh(0, t.body_h, kPopW, kFootH), p.foot);
    c.fill(gfx::xywh(0, t.body_h, kPopW, 1), p.divider);
    gfx::BtnState s;
    s.hot = t.hot == 1;
    gfx::draw_button(c, p, open_rect(), L"Open", 0, gfx::Btn::Secondary, s);
    if (has_leave()) {
        s.hot = t.hot == 2;
        gfx::draw_button(c, p, leave_rect(), v.test_run ? L"Stop test" : L"Leave meeting", 0, gfx::Btn::Danger, s);
    }
    c.end();
    EndPaint(hwnd, &ps);
}

void hide_popup()
{
    if (t.popup && IsWindowVisible(t.popup)) {
        ShowWindow(t.popup, SW_HIDE);
        t.popup_hidden_at = GetTickCount64();
    }
    if (t.popup) KillTimer(t.popup, kAlertTimer);
    t.alert = false;
    if (t.popup_open) {
        t.popup_open = false;
        modify_icon();   // hover tooltip back on
    }
}

int hit(LPARAM lp)
{
    const float k = t.dpi / 96.0f;
    const float x = static_cast<short>(LOWORD(lp)) / k, y = static_cast<short>(HIWORD(lp)) / k;
    if (gfx::contains(open_rect(), x, y)) return 1;
    if (has_leave() && gfx::contains(leave_rect(), x, y)) return 2;
    return 0;
}

LRESULT CALLBACK popup_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: paint_popup(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            hide_popup();
            return 0;
        }
        break;   // active: let Windows give it the keyboard focus (Esc closes it)
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) hide_popup();
        return 0;
    case WM_TIMER:
        if (wp == kAlertTimer) hide_popup();
        return 0;
    case WM_CLOSE: hide_popup(); return 0;   // Alt+F4: hide, keep the window for next time
    case WM_NCDESTROY:
        if (t.popup == hwnd) t.popup = nullptr;
        break;
    case WM_MOUSEMOVE: {
        if (!t.tracking) {
            TRACKMOUSEEVENT tme{static_cast<DWORD>(sizeof tme), TME_LEAVE, hwnd, 0};
            t.tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const int h = hit(lp);
        if (h != t.hot) {
            t.hot = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        t.tracking = false;
        if (t.hot) {
            t.hot = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE;
    case WM_LBUTTONUP: {
        const int h = hit(lp);
        hide_popup();
        PostMessageW(t.owner, WM_COMMAND, h == 2 ? CMD_STOP : CMD_OPEN, 0);
        return 0;
    }
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ensure_popup()
{
    if (t.popup) return;
    t.popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kPopupClass, L"SimpleSpeaker Feed status", WS_POPUP, 0,
                              0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    apply_frame_colors();
}

// Places the pop-up next to the screen point `a` (the icon). activate = false: an
// error pop-up that doesn't take the focus and hides itself after a while.
void place_popup(POINT a, bool activate)
{
    t.anchor = a;
    HMONITOR mon = MonitorFromPoint(a, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    t.dpi = monitor_dpi(mon);
    t.body_h = body_height();

    const RECT &wk = mi.rcWork, &full = mi.rcMonitor;
    const int w = MulDiv(static_cast<int>(kPopW), t.dpi, 96),
              h = MulDiv(static_cast<int>(t.body_h + kFootH + 0.5f), t.dpi, 96), gap = MulDiv(12, t.dpi, 96);
    const int ax = static_cast<int>(a.x), ay = static_cast<int>(a.y);
    int x = ax - w / 2, y = ay - h - gap;   // default: above the click
    if (wk.bottom < full.bottom && ay >= wk.bottom) y = static_cast<int>(wk.bottom) - h - gap;   // taskbar at the bottom
    else if (wk.top > full.top && ay < wk.top) y = static_cast<int>(wk.top) + gap;               // ... at the top
    else if (wk.left > full.left && ax < wk.left) { x = static_cast<int>(wk.left) + gap; y = ay - h / 2; }
    else if (wk.right < full.right && ax >= wk.right) { x = static_cast<int>(wk.right) - w - gap; y = ay - h / 2; }
    x = std::max(static_cast<int>(wk.left) + gap, std::min(x, static_cast<int>(wk.right) - w - gap));
    y = std::max(static_cast<int>(wk.top) + gap, std::min(y, static_cast<int>(wk.bottom) - h - gap));

    t.popup_open = true;
    t.hot = 0;
    t.alert = !activate;
    modify_icon();   // no hover tooltip on top of the pop-up
    SetWindowPos(t.popup, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW | (activate ? 0u : static_cast<UINT>(SWP_NOACTIVATE)));
    InvalidateRect(t.popup, nullptr, FALSE);
    if (activate) {
        KillTimer(t.popup, kAlertTimer);
        SetForegroundWindow(t.popup);   // so a click elsewhere closes it
        if (GetForegroundWindow() != t.popup) SetTimer(t.popup, kAlertTimer, kAlertMs, nullptr);   // refused
    } else {
        SetTimer(t.popup, kAlertTimer, kAlertMs, nullptr);
    }
}

void show_popup(POINT fallback, bool activate)
{
    ensure_popup();
    if (!t.popup) return;
    // Anchor on the icon (or where it was clicked, e.g. in the overflow area).
    POINT a = fallback;
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof id;
    id.hWnd = t.owner;
    id.uID = kIconId;
    RECT ir{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &ir)) && ir.right > ir.left) {
        POINT c{(ir.left + ir.right) / 2, (ir.top + ir.bottom) / 2};
        // The rect of an icon hidden in the closed overflow area is off on its own: trust the click then.
        if (!activate || (std::abs(static_cast<int>(c.x - a.x)) < 200 && std::abs(static_cast<int>(c.y - a.y)) < 200))
            a = c;
    }
    place_popup(a, activate);
}

void click(POINT where)
{
    if (GetTickCount64() - t.dblclick_at < 600) return;   // the second click of a double-click
    if (t.popup && IsWindowVisible(t.popup)) {
        if (t.alert) show_popup(where, true);   // the error pop-up: keep it, now as the normal one
        else hide_popup();
        return;
    }
    // Clicking the icon while the pop-up is open closes it (it loses focus first): don't reopen it.
    if (GetTickCount64() - t.popup_hidden_at < 300) return;
    show_popup(where, true);
}

void show_menu(POINT where)
{
    hide_popup();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_OPEN, L"Open SimpleSpeaker Feed");
    AppendMenuW(m, MF_STRING | (t.view.running ? 0u : static_cast<UINT>(MF_GRAYED)), CMD_STOP,
                t.view.test_run ? L"Stop the test pattern" : L"Stop (leave the meeting)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_EXIT, L"Exit");
    SetMenuDefaultItem(m, CMD_OPEN, FALSE);
    SetForegroundWindow(t.owner);   // or the menu won't close when clicking elsewhere
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(m, align | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD |
                                                           TPM_NONOTIFY,
                                                       where.x, where.y, t.owner, nullptr));
    PostMessageW(t.owner, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd) PostMessageW(t.owner, WM_COMMAND, cmd, 0);
}

} // namespace

bool create(HWND owner)
{
    t.owner = owner;
    t.taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(owner, t.taskbar_created, MSGFLT_ALLOW, nullptr);   // also when run as admin
    for (int k = 0; k < KINDS; ++k) t.icons[k] = load_small(kIconRes[k]);
    t.view.status = L"Not running";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = popup_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kPopupClass;
    RegisterClassExW(&wc);

    add_icon();
    return t.added;
}

void destroy()
{
    // Owner off and pop-up gone first: hiding the pop-up would otherwise re-add the icon.
    HWND owner = t.owner;
    t.owner = nullptr;
    if (t.popup) DestroyWindow(t.popup);
    t.popup = nullptr;
    if (t.added && owner) {
        NOTIFYICONDATAW n = base();
        n.hWnd = owner;
        Shell_NotifyIconW(NIM_DELETE, &n);
    }
    t.added = false;
    for (HICON &i : t.icons)
        if (i) DestroyIcon(i), i = nullptr;
    if (t.small_app) DestroyIcon(t.small_app);
    t.small_app = nullptr;
    t.owner = nullptr;
}

void update(const View &v)
{
    const Kind k = kind_for(v.phase);
    const std::wstring before = tip_text();
    const Kind kind_before = t.kind;
    t.kind = k;
    t.view = v;
    if (k != kind_before || tip_text() != before) modify_icon();
    if (t.popup && IsWindowVisible(t.popup)) {
        if (body_height() != t.body_h) place_popup(t.anchor, !t.alert);   // new height
        else InvalidateRect(t.popup, nullptr, FALSE);
    }
}

void set_dark(bool dark)
{
    if (dark == t.dark) return;
    t.dark = dark;
    apply_frame_colors();
    if (t.popup && IsWindowVisible(t.popup)) InvalidateRect(t.popup, nullptr, FALSE);
}

bool notify_error(const std::wstring &text)
{
    // Our own pop-up above the tray, not a shell balloon (NIF_INFO): on some Windows builds
    // a balloon makes Explorer crash.
    if (!t.owner) return false;
    if (!text.empty()) {
        t.view.status = text;
        t.view.title = text;
    }
    t.view.phase = ui::Phase::Failed;
    t.view.name.clear();
    t.view.initials.clear();
    t.view.meta = L"Click to open the window";
    t.kind = FAILED;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    show_popup(POINT{wa.right - 1, wa.bottom - 1}, false);   // (the corner, if the icon's place is unknown)
    return t.popup && IsWindowVisible(t.popup);
}

HWND show_popup_at(POINT where)
{
    ensure_popup();
    if (t.popup) place_popup(where, true);
    return t.popup;
}

bool handle(HWND, UINT msg, WPARAM wp, LPARAM lp, LRESULT &result)
{
    if (t.taskbar_created && msg == t.taskbar_created) {   // Explorer restarted: the icon is gone
        t.added = false;
        if (t.owner) {
            for (int k = 0; k < KINDS; ++k) {   // also sent after a display-scale change
                if (HICON i = load_small(kIconRes[k])) {
                    if (t.icons[k]) DestroyIcon(t.icons[k]);
                    t.icons[k] = i;
                }
            }
            add_icon();
        }
        result = 0;
        return true;
    }
    if (msg != WM_TRAY) return false;
    result = 0;
    // Version 4: event in LOWORD(lParam), anchor point in wParam.
    POINT at{static_cast<short>(LOWORD(wp)), static_cast<short>(HIWORD(wp))};
    switch (LOWORD(lp)) {
    case NIN_SELECT:
    case NIN_KEYSELECT: click(at); break;
    case WM_LBUTTONDBLCLK:
        hide_popup();
        t.dblclick_at = GetTickCount64();
        PostMessageW(t.owner, WM_COMMAND, CMD_OPEN, 0);
        break;
    case WM_CONTEXTMENU: show_menu(at); break;
    default: break;
    }
    return true;
}

} // namespace tray

#endif
