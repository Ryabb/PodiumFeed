#include "config.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace {
std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool to_bool(const std::string &v, bool dflt)
{
    std::string s = v;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    if (s == "1" || s == "true" || s == "yes" || s == "on") return true;
    if (s == "0" || s == "false" || s == "no" || s == "off") return false;
    return dflt;
}

bool to_int(const std::string &v, int &out)
{
    try {
        size_t used = 0;
        const int n = std::stoi(v, &used);
        if (used != v.size()) return false;
        out = n;
        return true;
    } catch (...) {
        return false;
    }
}

bool to_double(const std::string &v, double &out)
{
    try {
        size_t used = 0;
        const double n = std::stod(v, &used);
        if (used != v.size()) return false;
        out = n;
        return true;
    } catch (...) {
        return false;
    }
}
} // namespace

std::map<std::string, std::string> parse_env(const std::string &text)
{
    std::map<std::string, std::string> kv;
    // Notepad / PowerShell 5.1 may start the file with a UTF-8 byte-order mark.
    std::istringstream in(text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? text.substr(3) : text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("export ", 0) == 0) line = trim(line.substr(7));
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'') && val.back() == val.front()) {
            val = val.substr(1, val.size() - 2);
        } else {
            const size_t hash = val.find(" #");      // inline comment on unquoted values
            if (hash != std::string::npos) val = trim(val.substr(0, hash));
        }
        if (!key.empty()) kv[key] = val;
    }
    return kv;
}

bool read_file(const std::string &path, std::string &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string Config::apply(const std::map<std::string, std::string> &kv)
{
    std::string problems;
    auto get = [&](const char *k) -> const std::string * {
        auto it = kv.find(k);
        return (it == kv.end() || it->second.empty()) ? nullptr : &it->second;
    };
    auto bad = [&](const char *k) { problems += std::string(k) + " has an invalid value; using the default.\n"; };

    if (auto v = get("ZOOM_SDK_CLIENT_ID")) client_id = *v;
    if (auto v = get("ZOOM_SDK_CLIENT_SECRET")) client_secret = *v;
    if (auto v = get("ZOOM_ZAK")) zak = *v;
    if (auto v = get("ZOOM_OBF_TOKEN")) obf_token = *v;
    if (auto v = get("SIGN_IN_SERVICE")) sign_in_service = *v;
    if (auto v = get("MEETING_ID")) meeting_id = *v;
    if (auto v = get("MEETING_PASSCODE")) meeting_passcode = *v;
    if (auto v = get("BOT_NAME")) bot_name = *v;
    if (auto v = get("NDI_NAME")) ndi_name = *v;
    if (auto v = get("RESOLUTION")) {
        int r = 0;
        if (to_int(*v, r) && (r == 360 || r == 720 || r == 1080)) resolution = r; else bad("RESOLUTION");
    }
    if (auto v = get("SWITCH_DELAY_MS")) {
        int n = 0;
        if (to_int(*v, n) && n >= 0 && n <= 10000) switch_delay_ms = n; else bad("SWITCH_DELAY_MS");
    }
    if (auto v = get("MIN_HOLD_MS")) {
        int n = 0;
        if (to_int(*v, n) && n >= 0 && n <= 60000) min_hold_ms = n; else bad("MIN_HOLD_MS");
    }
    if (auto v = get("SILENCE_DB")) {
        double d = 0;
        if (to_double(*v, d) && d <= 0 && d >= -90) silence_db = d; else bad("SILENCE_DB");
    }
    if (auto v = get("VIDEO_ONLY"))   // older name, kept for existing .env files
        no_camera = to_bool(*v, no_camera == NoCamera::Skip) ? NoCamera::Skip : NoCamera::Picture;
    if (auto v = get("NO_CAMERA")) {   // wins over VIDEO_ONLY
        std::string m;
        for (char c : *v) m += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (m == "picture") no_camera = NoCamera::Picture;
        else if (m == "skip") no_camera = NoCamera::Skip;
        else bad("NO_CAMERA");
    }
    if (auto v = get("SEND_AUDIO")) send_audio = to_bool(*v, send_audio);
    if (auto v = get("NO_VIDEO")) {   // older name, kept for existing .env files
        if (*v == "black") idle_mode = IdleMode::Black;
        else if (*v == "hold") idle_mode = IdleMode::Hold;
        else bad("NO_VIDEO");
    }
    if (auto v = get("IDLE")) {
        std::string m;
        for (char c : *v) m += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (m == "hold") idle_mode = IdleMode::Hold;
        else if (m == "black") idle_mode = IdleMode::Black;
        else if (m == "transparent") idle_mode = IdleMode::Transparent;
        else if (m == "image") idle_mode = IdleMode::Image;
        else bad("IDLE");
    }
    if (auto v = get("IDLE_IMAGE")) { if (!v->empty()) idle_image = *v; }
    if (auto v = get("IDLE_AFTER_MS")) {
        int n = 0;
        if (to_int(*v, n) && n >= 0 && n <= 600000) idle_after_ms = n; else bad("IDLE_AFTER_MS");
    }
    if (auto v = get("CHAT")) {
        std::string m;
        for (char c : *v) m += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (m == "off" || m == "false" || m == "no") chat_mode = ChatMode::Off;
        else if (m == "source") chat_mode = ChatMode::Source;
        else if (m == "overlay") chat_mode = ChatMode::Overlay;
        else bad("CHAT");
    }
    if (auto v = get("CHAT_NDI_NAME")) chat_ndi_name = *v;
    if (auto v = get("CHAT_SHOW_SECONDS")) {
        int n = 0;
        if (to_int(*v, n) && n >= 2 && n <= 600) chat_show_ms = n * 1000; else bad("CHAT_SHOW_SECONDS");
    }
    if (auto v = get("CHAT_MAX")) {
        int n = 0;
        if (to_int(*v, n) && n >= 1 && n <= 8) chat_max = n; else bad("CHAT_MAX");
    }
    if (auto v = get("CHAT_PRIVATE")) chat_private = to_bool(*v, chat_private);
    if (auto v = get("THEME")) {
        std::string t;
        for (char c : *v) t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (t == "system" || t == "light" || t == "dark") theme = t; else bad("THEME");
    }
    if (auto v = get("CHAT_ZOOM")) {
        std::string s = *v;
        if (!s.empty() && s.back() == '%') s.pop_back();   // "150%" works too
        int n = 0;
        if (to_int(s, n) && n >= 50 && n <= 300) chat_zoom = n; else bad("CHAT_ZOOM");
    }
    auto lower = [](std::string s) {
        for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    if (chat_mode == ChatMode::Source && lower(chat_ndi_name) == lower(ndi_name)) {
        problems += "CHAT_NDI_NAME must differ from NDI_NAME; using \"" + ndi_name + " CHAT\".\n";
        chat_ndi_name = ndi_name + " CHAT";
    }
    return problems;
}

std::string normalize_meeting_id(const std::string &raw)
{
    std::string out;
    for (char c : raw) {
        if (c == ' ' || c == '-') continue;
        if (!std::isdigit(static_cast<unsigned char>(c))) return {};
        out += c;
    }
    return (out.size() >= 9 && out.size() <= 12) ? out : std::string{};
}
