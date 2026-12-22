#pragma once
// The settings window's look and wording, kept portable so it can be unit-tested
// on the Mac: the light/dark colour palettes, how the bot's status codes are
// shown (pill, title, hint), what the "now showing" card says, and small
// formatting helpers. The Win32 drawing lives in ui_gfx / settings_window.
#include <cstdint>
#include <string>

namespace ui {

// ---- colours (0xRRGGBB) -------------------------------------------------------

struct Palette {
    uint32_t bg;            // window background (main area)
    uint32_t side;          // sidebar background
    uint32_t caption;       // title bar (Windows 11 caption colour)
    uint32_t nav_hover, nav_sel;
    uint32_t card, card_line, divider, foot;   // cards, their border, row dividers, card footer strip
    uint32_t text, sub, dim;                   // main text, secondary text, disabled text
    uint32_t field, field_line, field_bottom;  // edit boxes
    uint32_t accent, accent_hover, accent_text;
    uint32_t btn, btn_line, btn_hover;         // secondary buttons
    uint32_t danger, danger_hover;
    uint32_t green, amber, red, gray;          // status dots
    uint32_t live_bg, live_fg, wait_bg, wait_fg, err_bg, err_fg, test_bg, test_fg, off_bg, off_fg;   // pills
    uint32_t info_bg, info_line;               // info banner
    uint32_t error_text;                       // inline field errors
    uint32_t toggle_off_line, knob_off;
    uint32_t badge;                            // round icon badge background
    uint32_t avatar_ring;                      // gap between avatar and its status ring
};
const Palette &palette(bool dark);

// THEME=system|light|dark (system = follow Windows' app mode).
enum class Theme { System, Light, Dark };
Theme parse_theme(const std::string &s);
const char *theme_text(Theme t);
bool theme_is_dark(Theme t, bool windows_apps_dark);

// ---- status -------------------------------------------------------------------

// What the window shows for the bot's "meeting" status code (see log.h).
enum class Phase {
    Idle,       // not running
    Starting,   // signing in / joining / connecting / reconnecting
    Waiting,    // needs someone: host to start, admit, or allow recording
    Live,       // in the meeting, sending video
    Test,       // test pattern
    Leaving,
    Failed,
};
Phase phase_for(const std::string &meeting_code, bool running, bool test_run);
// Pill text ("LIVE", "CONNECTING", ...); empty for Idle.
const char *pill_text(Phase p);
// Short sidebar status ("Live", "Connecting", "Not running", ...).
const char *short_status(Phase p);
// One line under the status explaining what's going on / what to do (may be empty).
std::string hint_for(const std::string &meeting_code, const std::string &bot_name);

// The "now showing" card, from the bot's "speaker" status (code + text).
struct ShowingView {
    std::string title;      // "Jane Doe" / "Nobody is talking" / "Test pattern"
    std::string subtitle;   // "Camera on" / "Camera off: showing their profile picture" / ...
    std::string initials;   // for the avatar; empty = draw a symbol instead
    bool person = false;    // a participant (avatar with initials) rather than a state
};
ShowingView showing_view(const std::string &speaker_code, const std::string &speaker_text);
// The activity-list line for a speaker change ("Showing Jane Doe", ...); empty = none.
std::string showing_event(const std::string &speaker_code, const std::string &speaker_text);

// ---- formatting ---------------------------------------------------------------

// 812345678 -> "812 345 678", 8123456789 -> "812 345 6789", 81234567890 -> "812 3456 7890".
// Anything that isn't a plain meeting ID comes back as it was.
std::string pretty_meeting_id(const std::string &id);
// Milliseconds -> "0:42:10" (hours always shown, so the width stays steady).
std::string format_elapsed(int64_t ms);

}  // namespace ui
