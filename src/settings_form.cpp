#include "settings_form.h"
#include <cctype>
#include <cstdio>
#include <set>
#include <sstream>

const std::vector<const char *> &settings_groups()
{
    static const std::vector<const char *> g = {"Meeting", "Video output", "Speaker switching",
                                                "When nobody is talking", "Chat pop-ups", "Appearance"};
    return g;
}

const std::vector<FieldDef> &settings_fields()
{
    static const std::vector<FieldDef> f = {
        {"MEETING_ID", "Meeting ID", FieldKind::Text, 0, "The Zoom meeting number. Spaces and dashes are fine.", {}},
        {"MEETING_PASSCODE", "Passcode", FieldKind::Password, 0, "The meeting passcode (leave empty if there is none).", {}},
        {"BOT_NAME", "Bot name", FieldKind::Text, 0, "The name the bot shows in the participant list.", {}},

        {"NDI_NAME", "NDI source name", FieldKind::Text, 1, "The name of the speaker source in OBS.", {}},
        {"RESOLUTION", "Resolution", FieldKind::Choice, 1, "Size of the speaker video.",
         {{"360", "360p (640 x 360)"}, {"720", "720p (1280 x 720)"}, {"1080", "1080p (1920 x 1080)"}}},
        {"SEND_AUDIO", "Send the meeting audio", FieldKind::Check, 1, "Send the mixed meeting audio with the NDI source.", {}},

        {"SWITCH_DELAY_MS", "Switch delay (ms)", FieldKind::Number, 2,
         "Someone must be the loudest this long before the feed cuts to them (0-10000).", {}},
        {"MIN_HOLD_MS", "Minimum hold (ms)", FieldKind::Number, 2,
         "Stay on a speaker at least this long (0-60000).", {}},
        {"SILENCE_DB", "Silence level (dB)", FieldKind::Number, 2,
         "Quieter than this doesn't count as talking (-90 to 0, e.g. -45).", {}},
        {"NO_CAMERA", "Camera-off speakers", FieldKind::Choice, 2, "What to show when the person talking has their camera off.",
         {{"picture", "Show their profile picture"}, {"skip", "Skip them"}}},

        {"IDLE", "Show", FieldKind::Choice, 3, "What the feed shows when nobody is talking.",
         {{"hold", "Keep the last picture"}, {"image", "A picture file"}, {"black", "Black"}, {"transparent", "Transparent"}}},
        {"IDLE_IMAGE", "Picture file", FieldKind::File, 3, "PNG or JPG, in the program folder or a full path.", {}},
        {"IDLE_AFTER_MS", "After (ms)", FieldKind::Number, 3, "Silence this long before switching to it (0-600000).", {}},

        {"CHAT", "Chat messages", FieldKind::Choice, 4, "Show Zoom chat messages as pop-ups in the bottom-left corner.",
         {{"off", "Off"}, {"source", "As their own NDI source"}, {"overlay", "On the speaker video"}}},
        {"CHAT_NDI_NAME", "Chat source name", FieldKind::Text, 4, "The name of the chat source in OBS.", {}},
        {"CHAT_SHOW_SECONDS", "Seconds on screen", FieldKind::Number, 4, "How long each message stays up (2-600).", {}},
        {"CHAT_MAX", "Messages at once", FieldKind::Number, 4, "Messages on screen at the same time (1-8).", {}},
        {"CHAT_ZOOM", "Size (%)", FieldKind::Number, 4, "Size of the pop-ups: 150 = half again as big (50-300).", {}},
        {"CHAT_PRIVATE", "Show private messages to the bot", FieldKind::Check, 4,
         "Also show messages sent privately to the bot.", {}},

        {"THEME", "Theme", FieldKind::Choice, 5, "Colours of this window.",
         {{"system", "Use the Windows setting"}, {"light", "Light"}, {"dark", "Dark"}}},
    };
    return f;
}

namespace {
std::string fmt_double(double d)
{
    char b[32];
    std::snprintf(b, sizeof b, "%g", d);
    return b;
}

const char *idle_text(IdleMode m)
{
    switch (m) {
    case IdleMode::Black: return "black";
    case IdleMode::Transparent: return "transparent";
    case IdleMode::Image: return "image";
    default: return "hold";
    }
}

const char *chat_text(ChatMode m)
{
    switch (m) {
    case ChatMode::Source: return "source";
    case ChatMode::Overlay: return "overlay";
    default: return "off";
    }
}

std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
} // namespace

std::map<std::string, std::string> config_values(const Config &c)
{
    auto b = [](bool v) { return std::string(v ? "true" : "false"); };
    return {
        {"MEETING_ID", c.meeting_id},
        {"MEETING_PASSCODE", c.meeting_passcode},
        {"BOT_NAME", c.bot_name},
        {"NDI_NAME", c.ndi_name},
        {"RESOLUTION", std::to_string(c.resolution)},
        {"SEND_AUDIO", b(c.send_audio)},
        {"SWITCH_DELAY_MS", std::to_string(c.switch_delay_ms)},
        {"MIN_HOLD_MS", std::to_string(c.min_hold_ms)},
        {"SILENCE_DB", fmt_double(c.silence_db)},
        {"NO_CAMERA", c.no_camera == NoCamera::Skip ? "skip" : "picture"},
        {"IDLE", idle_text(c.idle_mode)},
        {"IDLE_IMAGE", c.idle_image},
        {"IDLE_AFTER_MS", std::to_string(c.idle_after_ms)},
        {"CHAT", chat_text(c.chat_mode)},
        {"CHAT_NDI_NAME", c.chat_ndi_name},
        {"CHAT_SHOW_SECONDS", std::to_string(c.chat_show_ms / 1000)},
        {"CHAT_MAX", std::to_string(c.chat_max)},
        {"CHAT_ZOOM", std::to_string(c.chat_zoom)},
        {"CHAT_PRIVATE", b(c.chat_private)},
        {"THEME", c.theme},
    };
}

std::string env_value_text(const std::string &raw)
{
    std::string v;
    for (char c : raw)
        if (c != '\r' && c != '\n') v += c;
    const bool needs_quotes =
        !v.empty() && (std::isspace(static_cast<unsigned char>(v.front())) ||
                       std::isspace(static_cast<unsigned char>(v.back())) || v.front() == '"' ||
                       v.front() == '\'' || v.find(" #") != std::string::npos || v.find("\t#") != std::string::npos);
    return needs_quotes ? "\"" + v + "\"" : v;
}

std::string update_env_text(const std::string &text_in, const std::map<std::string, std::string> &values)
{
    static const std::string bom = "\xEF\xBB\xBF";
    const bool has_bom = text_in.compare(0, 3, bom) == 0;
    const std::string text = has_bom ? text_in.substr(3) : text_in;
    const std::string nl = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";

    std::vector<std::string> lines;
    {
        std::string cur;
        for (char c : text) {
            if (c == '\n') {
                if (!cur.empty() && cur.back() == '\r') cur.pop_back();
                lines.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) lines.push_back(cur);
    }

    std::set<std::string> found;
    std::map<size_t, std::string> lines_before;   // comment lines to insert above line i
    for (std::string &line : lines) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        const size_t lead = line.find_first_not_of(" \t");
        std::string rest = line.substr(lead);
        std::string prefix = line.substr(0, lead);
        if (rest.rfind("export ", 0) == 0) {
            prefix += "export ";
            rest = rest.substr(7);
        }
        const size_t eq = rest.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(rest.substr(0, eq));
        auto it = values.find(key);
        if (it == values.end()) continue;
        found.insert(key);
        // Keep an inline comment ("600     # why") on unquoted values.
        const std::string old = rest.substr(eq + 1);
        const std::string ot = trim(old);
        std::string comment;
        if (!(ot.size() >= 2 && (ot.front() == '"' || ot.front() == '\'') && ot.back() == ot.front())) {
            size_t h = old.find(" #");
            if (h == std::string::npos) h = old.find("\t#");
            if (h != std::string::npos) {
                size_t s = h;
                while (s > 0 && (old[s - 1] == ' ' || old[s - 1] == '\t')) --s;
                comment = old.substr(s);
            }
        }
        const std::string v = env_value_text(it->second);
        // An empty or quoted value can't have a comment after it (parse_env would
        // read the comment as the value), so the comment moves to its own line.
        if (!comment.empty() && (v.empty() || v.front() == '"')) {
            const size_t hash = comment.find('#');
            lines_before[&line - &lines[0]] = prefix.substr(0, lead) + comment.substr(hash);
            comment.clear();
        }
        line = prefix + rest.substr(0, eq) + "=" + v + comment;
    }
    if (!lines_before.empty()) {
        std::vector<std::string> with;
        for (size_t i = 0; i < lines.size(); ++i) {
            auto b = lines_before.find(i);
            if (b != lines_before.end()) with.push_back(b->second);
            with.push_back(lines[i]);
        }
        lines.swap(with);
    }

    auto join = [&](const std::vector<std::string> &ls) {
        std::string o;
        for (const std::string &l : ls) o += l + nl;
        return o;
    };

    // Keys not in the file: add only those that don't already come out right
    // (default value, or an older key such as VIDEO_ONLY deciding it).
    const std::string updated = join(lines);
    Config got;
    got.apply(parse_env(updated));
    const std::map<std::string, std::string> now = config_values(got);
    std::vector<std::string> add;
    for (const auto &kv : values) {
        if (found.count(kv.first)) continue;
        auto n = now.find(kv.first);
        if (n != now.end() && n->second == kv.second) continue;
        add.push_back(kv.first + "=" + env_value_text(kv.second));
    }
    if (!add.empty()) {
        const std::string header = "# Saved by the settings window";
        bool have_header = false;
        for (const std::string &l : lines) have_header |= trim(l) == header;
        if (!have_header) {
            if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
            lines.push_back(header);
        }
        for (const std::string &a : add) lines.push_back(a);
    }
    return (has_bom ? bom : std::string()) + join(lines);
}

bool parse_status_line(const std::string &line_in, std::string &key, std::string &code, std::string &text)
{
    std::string line = line_in;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.compare(0, 2, "@@") != 0) return false;
    const size_t a = line.find('\t', 2);
    if (a == std::string::npos) return false;
    const size_t b = line.find('\t', a + 1);
    if (b == std::string::npos) return false;
    key = line.substr(2, a - 2);
    code = line.substr(a + 1, b - a - 1);
    text = line.substr(b + 1);
    return !key.empty();
}
