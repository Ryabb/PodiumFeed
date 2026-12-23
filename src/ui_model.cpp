#include "ui_model.h"

#include "speaker_card.h"   // name_initials

#include <cctype>
#include <cstdio>

namespace ui {

const Palette &palette(bool dark)
{
    // Light: Windows 11 Settings. Dark: the navy of the app icon (as in OBS-style consoles).
    static const Palette light = {
        /*bg*/ 0xF3F3F3, /*side*/ 0xF3F3F3, /*caption*/ 0xF3F3F3,
        /*nav_hover*/ 0xEAEAEA, /*nav_sel*/ 0xE6E6E6,
        /*card*/ 0xFBFBFB, /*card_line*/ 0xE5E5E5, /*divider*/ 0xEBEBEB, /*foot*/ 0xF6F6F6,
        /*text*/ 0x1B1B1B, /*sub*/ 0x5F5F5F, /*dim*/ 0xA3A3A3,
        /*field*/ 0xFFFFFF, /*field_line*/ 0xE0E0E0, /*field_bottom*/ 0x8A8A8A,
        /*accent*/ 0x1F6FEB, /*accent_hover*/ 0x1A62D4, /*accent_text*/ 0xFFFFFF,
        /*btn*/ 0xFFFFFF, /*btn_line*/ 0xD6D6D6, /*btn_hover*/ 0xF5F5F5,
        /*danger*/ 0xC42B1C, /*danger_hover*/ 0xAE2517,
        /*green*/ 0x13A10E, /*amber*/ 0xE0A100, /*red*/ 0xD13438, /*gray*/ 0x8A8A8A,
        /*live*/ 0xDFF6DD, 0x0F5A0F, /*wait*/ 0xFFF4CE, 0x7A4D00, /*err*/ 0xFDE7E9, 0xA4262C,
        /*test*/ 0xDCEBFF, 0x1A4FA0, /*off*/ 0xEBEBEB, 0x5F5F5F,
        /*info*/ 0xEAF2FD, 0xC9DDF8,
        /*error_text*/ 0xC42B1C,
        /*toggle_off_line*/ 0x8A8A8A, /*knob_off*/ 0x5F5F5F,
        /*badge*/ 0xEDEDED,
        /*avatar_ring*/ 0xFBFBFB,
    };
    static const Palette darkp = {
        /*bg*/ 0x111827, /*side*/ 0x0D1421, /*caption*/ 0x0D1421,
        /*nav_hover*/ 0x172131, /*nav_sel*/ 0x1C2738,
        /*card*/ 0x182131, /*card_line*/ 0x2A3647, /*divider*/ 0x243043, /*foot*/ 0x141D2B,
        /*text*/ 0xE7ECF3, /*sub*/ 0x93A1B5, /*dim*/ 0x56657A,
        /*field*/ 0x0B111C, /*field_line*/ 0x2A3647, /*field_bottom*/ 0x3D4D63,
        /*accent*/ 0x3B8CFF, /*accent_hover*/ 0x5A9EFF, /*accent_text*/ 0xFFFFFF,
        /*btn*/ 0x1E293B, /*btn_line*/ 0x2F3D52, /*btn_hover*/ 0x26344A,
        /*danger*/ 0xDC2626, /*danger_hover*/ 0xEF4444,
        /*green*/ 0x22C55E, /*amber*/ 0xF5A524, /*red*/ 0xEF4444, /*gray*/ 0x64748B,
        /*live*/ 0x123A24, 0x86EFAC, /*wait*/ 0x3D2E10, 0xF5C76B, /*err*/ 0x3F1D1D, 0xFCA5A5,
        /*test*/ 0x172B4D, 0x9CC6FF, /*off*/ 0x232E40, 0x93A1B5,
        /*info*/ 0x162640, 0x24406A,
        /*error_text*/ 0xFC8181,
        /*toggle_off_line*/ 0x5B6B82, /*knob_off*/ 0x93A1B5,
        /*badge*/ 0x1E293B,
        /*avatar_ring*/ 0x182131,
    };
    return dark ? darkp : light;
}

Theme parse_theme(const std::string &s)
{
    std::string v;
    for (char c : s) v += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (v == "light") return Theme::Light;
    if (v == "dark") return Theme::Dark;
    return Theme::System;
}

const char *theme_text(Theme t)
{
    switch (t) {
    case Theme::Light: return "light";
    case Theme::Dark: return "dark";
    default: return "system";
    }
}

bool theme_is_dark(Theme t, bool windows_apps_dark)
{
    if (t == Theme::Dark) return true;
    if (t == Theme::Light) return false;
    return windows_apps_dark;
}

Phase phase_for(const std::string &code, bool running, bool test_run)
{
    if (!running) return code == "failed" ? Phase::Failed : Phase::Idle;
    if (code == "failed") return Phase::Failed;
    if (code == "leaving") return Phase::Leaving;
    if (test_run || code == "test") return code == "test" ? Phase::Test : Phase::Starting;
    if (code == "live") return Phase::Live;
    if (code == "waiting_host" || code == "waiting_room" || code == "waiting_permission" || code == "waiting_user")
        return Phase::Waiting;
    return Phase::Starting;   // starting, signing_in, joining, connecting, in_meeting, reconnecting, ended
}

const char *pill_text(Phase p)
{
    switch (p) {
    case Phase::Starting: return "CONNECTING";
    case Phase::Waiting: return "WAITING";
    case Phase::Live: return "LIVE";
    case Phase::Test: return "TEST PATTERN";
    case Phase::Leaving: return "LEAVING";
    case Phase::Failed: return "ERROR";
    default: return "";
    }
}

const char *short_status(Phase p)
{
    switch (p) {
    case Phase::Starting: return "Connecting";
    case Phase::Waiting: return "Waiting";
    case Phase::Live: return "Live";
    case Phase::Test: return "Test pattern";
    case Phase::Leaving: return "Leaving";
    case Phase::Failed: return "Stopped with an error";
    default: return "Not running";
    }
}

std::string hint_for(const std::string &code, const std::string &bot_name)
{
    const std::string who = "\xE2\x80\x9C" + (bot_name.empty() ? std::string("SimpleSpeaker Feed") : bot_name) + "\xE2\x80\x9D";
    if (code == "waiting_host") return "It joins as soon as the host starts the meeting.";
    if (code == "waiting_user")
        return "Join the meeting in Zoom yourself, as the Zoom user you signed in with. " + who +
               " follows as soon as you're in.";
    if (code == "service_retry") return "Can't reach the sign-in service. It keeps trying.";
    if (code == "waiting_room") return "Admit " + who + " from the waiting room in Zoom.";
    if (code == "waiting_permission")
        return "In Zoom, the host allows recording for " + who + " or makes it a co-host.";
    if (code == "reconnecting") return "Zoom lost the connection. It keeps trying.";
    if (code == "in_meeting") return "Asking the host for permission to record.";
    if (code == "leaving") return "Telling Zoom the bot is leaving.";
    if (code == "starting" || code == "signing_in" || code == "joining" || code == "connecting")
        return "This usually takes a few seconds.";
    return "";
}

ShowingView showing_view(const std::string &code, const std::string &text)
{
    ShowingView v;
    if (code == "video" || code == "card") {
        v.title = text;
        if (v.title.empty()) v.title = "Someone";
        v.subtitle = code == "card" ? "Camera off: showing their profile picture" : "Camera on";
        v.initials = name_initials(v.title);
        v.person = true;
    } else if (code == "hold" || code == "idle") {
        v.title = "Nobody is talking";
        v.subtitle = text;
    } else if (code == "test") {
        v.title = "Test pattern";
        v.subtitle = "Colour bars and a tone, no meeting";
    } else {
        v.title = "Waiting for someone to talk";
    }
    return v;
}

std::string showing_event(const std::string &code, const std::string &text)
{
    const ShowingView v = showing_view(code, text);
    if (code == "video") return "Showing " + v.title;
    if (code == "card") return "Showing " + v.title + " (profile picture)";
    if (code == "hold" || code == "idle") {
        std::string s = v.subtitle.empty() ? std::string("idle") : v.subtitle;
        s[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[0])));
        return "Nobody talking (" + s + ")";
    }
    if (code == "test") return "";   // (the meeting status already says so)
    return v.title;
}

std::string pretty_meeting_id(const std::string &id)
{
    for (char c : id)
        if (!std::isdigit(static_cast<unsigned char>(c))) return id;
    auto groups = [&](int a, int b) { return id.substr(0, a) + " " + id.substr(a, b) + " " + id.substr(a + b); };
    switch (id.size()) {
    case 9: return groups(3, 3);
    case 10: return groups(3, 3);
    case 11: return groups(3, 4);
    default: return id;
    }
}

std::string format_elapsed(int64_t ms)
{
    if (ms < 0) ms = 0;
    const int64_t s = ms / 1000;
    char b[32];
    std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", static_cast<long long>(s / 3600),
                  static_cast<long long>(s / 60 % 60), static_cast<long long>(s % 60));
    return b;
}

}  // namespace ui
