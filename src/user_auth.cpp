#include "user_auth.h"
#include "jwt.h"

#include <cctype>
#include <cstdlib>
#include <sstream>

namespace user_auth {

std::string pkce_challenge(const std::string &verifier)
{
    return jwt::base64url(jwt::sha256_raw(verifier));
}

std::string url_encode(const std::string &s)
{
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

namespace {
int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string url_decode(const std::string &s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') out += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && hexval(s[i + 1]) >= 0 && hexval(s[i + 2]) >= 0) {
            out += static_cast<char>(hexval(s[i + 1]) * 16 + hexval(s[i + 2]));
            i += 2;
        } else out += s[i];
    }
    return out;
}

// Strip "GET " ... " HTTP/1.1" from a request line; leave URLs alone.
std::string target_of(const std::string &s)
{
    std::string t = s;
    const size_t sp = t.find(' ');
    if (sp != std::string::npos && t.compare(0, 4, "http") != 0) {
        t = t.substr(sp + 1);
        const size_t sp2 = t.find(' ');
        if (sp2 != std::string::npos) t = t.substr(0, sp2);
    }
    return t;
}
} // namespace

std::string normalize_service_url(const std::string &url_in)
{
    std::string url = url_in;
    while (!url.empty() && (url.back() == '/' || url.back() == ' ')) url.pop_back();
    while (!url.empty() && url.front() == ' ') url.erase(0, 1);
    Url u;
    if (!split_url(url, u) || u.path != "/") return {};
    if (!u.https && u.host != "127.0.0.1" && u.host != "localhost") return {};
    return url;
}

bool split_url(const std::string &url, Url &out)
{
    out = Url{};
    std::string rest;
    if (url.compare(0, 8, "https://") == 0) {
        out.https = true;
        out.port = 443;
        rest = url.substr(8);
    } else if (url.compare(0, 7, "http://") == 0) {
        out.https = false;
        out.port = 80;
        rest = url.substr(7);
    } else {
        return false;
    }
    const size_t slash = rest.find_first_of("/?#");
    std::string hostport = rest.substr(0, slash);
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    if (!out.path.empty() && out.path[0] != '/') out.path = "/" + out.path;
    const size_t hash = out.path.find('#');
    if (hash != std::string::npos) out.path.resize(hash);
    if (hostport.find('@') != std::string::npos) return false;   // no user:pass@
    const size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        const std::string port = hostport.substr(colon + 1);
        if (port.empty() || port.size() > 5) return false;
        for (char c : port)
            if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        out.port = std::atoi(port.c_str());
        if (out.port < 1 || out.port > 65535) return false;
        hostport.resize(colon);
    }
    if (hostport.empty()) return false;
    for (char c : hostport)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') return false;
    out.host = hostport;
    return true;
}

std::string login_url(const std::string &service, const std::string &code_challenge, const std::string &state)
{
    return service + "/v1/login?state=" + url_encode(state) + "&code_challenge=" + url_encode(code_challenge);
}

std::string token_body(const std::string &code, const std::string &verifier)
{
    return "code=" + url_encode(code) + "&code_verifier=" + url_encode(verifier);
}

std::string refresh_body(const std::string &refresh_token)
{
    return "refresh_token=" + url_encode(refresh_token);
}

std::string join_body(uint64_t meeting_number)
{
    return "meeting_number=" + std::to_string(meeting_number);
}

std::string query_param(const std::string &url_or_request_line, const std::string &key)
{
    const std::string t = target_of(url_or_request_line);
    const size_t q = t.find('?');
    if (q == std::string::npos) return {};
    std::string query = t.substr(q + 1);
    const size_t hash = query.find('#');
    if (hash != std::string::npos) query.resize(hash);
    size_t pos = 0;
    while (pos <= query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        const std::string pair = query.substr(pos, amp - pos);
        const size_t eq = pair.find('=');
        const std::string k = url_decode(pair.substr(0, eq));
        if (k == key) return eq == std::string::npos ? std::string() : url_decode(pair.substr(eq + 1));
        pos = amp + 1;
    }
    return {};
}

std::string request_path(const std::string &request_line)
{
    std::string t = target_of(request_line);
    const size_t q = t.find('?');
    if (q != std::string::npos) t.resize(q);
    return t;
}

Callback check_callback(const std::string &request_line, const std::string &expected_state, std::string &code)
{
    code.clear();
    if (request_line.compare(0, 4, "GET ") != 0 || request_path(request_line) != "/callback") return Callback::Ignore;
    if (expected_state.empty() || query_param(request_line, "state") != expected_state) return Callback::BadState;
    if (!query_param(request_line, "error").empty()) return Callback::Denied;
    code = query_param(request_line, "code");
    if (code.empty() || code.size() > 2048) {
        code.clear();
        return Callback::Denied;
    }
    return Callback::Code;
}

std::string callback_page(bool ok, const std::string &message)
{
    std::string esc;
    for (char c : message) {
        if (c == '<') esc += "&lt;";
        else if (c == '>') esc += "&gt;";
        else if (c == '&') esc += "&amp;";
        else if (c == '"') esc += "&quot;";
        else esc += c;
    }
    return "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><title>SimpleSpeaker Feed</title>"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><style>"
           "body{font:16px/1.5 'Segoe UI',system-ui,sans-serif;background:#f3f3f3;color:#1b1b1b;margin:0;"
           "display:flex;min-height:100vh;align-items:center;justify-content:center}"
           "main{background:#fff;border:1px solid #e5e5e5;border-radius:12px;padding:32px 40px;max-width:460px;"
           "box-shadow:0 2px 8px rgba(0,0,0,.06)}h1{font-size:22px;margin:0 0 8px}"
           "p{margin:0;color:#5f5f5f}.ok{color:#0f7b0f}.err{color:#c42b1c}"
           "@media(prefers-color-scheme:dark){body{background:#202020;color:#fff}"
           "main{background:#2b2b2b;border-color:#3a3a3a}p{color:#c5c5c5}.ok{color:#6ccb5f}.err{color:#ff99a4}}"
           "</style></head><body><main><h1 class=\"" +
           std::string(ok ? "ok" : "err") + "\">" + (ok ? "Signed in" : "Sign-in didn't finish") + "</h1><p>" + esc +
           "</p></main></body></html>";
}

namespace {
// Position just after `"key"` and the following ':' at the top level, or npos.
size_t value_pos(const std::string &json, const std::string &key)
{
    const std::string needle = "\"" + key + "\"";
    int depth = 0;
    bool in_str = false;
    for (size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (in_str) {
            if (c == '\\') ++i;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '{' || c == '[') { ++depth; continue; }
        if (c == '}' || c == ']') { --depth; continue; }
        if (c != '"') continue;
        if (depth == 1 && json.compare(i, needle.size(), needle) == 0) {
            size_t j = i + needle.size();
            while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
            if (j < json.size() && json[j] == ':') {
                ++j;
                while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                return j;
            }
        }
        in_str = true;
    }
    return std::string::npos;
}
} // namespace

std::string json_string(const std::string &json, const std::string &key)
{
    size_t i = value_pos(json, key);
    if (i == std::string::npos || i >= json.size() || json[i] != '"') return {};
    std::string out;
    for (++i; i < json.size() && json[i] != '"'; ++i) {
        if (json[i] != '\\' || i + 1 >= json.size()) { out += json[i]; continue; }
        const char e = json[++i];
        switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
            if (i + 4 >= json.size()) return out;
            const unsigned cp = static_cast<unsigned>(std::strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16));
            i += 4;
            if (cp < 0x80) out += static_cast<char>(cp);
            else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
            else { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
            break;
        }
        default: out += e;   // \" \\ \/
        }
    }
    return out;
}

bool json_number(const std::string &json, const std::string &key, int64_t &out)
{
    const size_t i = value_pos(json, key);
    if (i == std::string::npos || i >= json.size()) return false;
    if (!(std::isdigit(static_cast<unsigned char>(json[i])) || json[i] == '-')) return false;
    out = std::strtoll(json.c_str() + i, nullptr, 10);
    return true;
}

Reply parse_token_reply(int status, const std::string &body, Tokens &out, std::string &message)
{
    out = Tokens{};
    message = json_string(body, "message");
    if (status == 200) {
        out.access_token = json_string(body, "access_token");
        out.refresh_token = json_string(body, "refresh_token");
        if (!json_number(body, "expires_in", out.expires_in)) out.expires_in = 3600;
        if (!out.access_token.empty() && !out.refresh_token.empty()) return Reply::Ok;
        message = "The sign-in service sent an unexpected reply.";
        return Reply::Error;
    }
    if (status == 401) {
        if (message.empty()) message = "Zoom refused the sign-in. Sign in with Zoom again.";
        return Reply::SignedOut;
    }
    if (message.empty()) message = "The sign-in service answered with HTTP " + std::to_string(status) + ".";
    return Reply::Error;
}

Reply parse_join_reply(int status, const std::string &body, JoinTokens &out, std::string &message)
{
    out = JoinTokens{};
    message = json_string(body, "message");
    if (status == 200) {
        out.jwt = json_string(body, "jwt");
        out.obf_token = json_string(body, "obf_token");
        if (!json_number(body, "jwt_expires_in", out.jwt_expires_in)) out.jwt_expires_in = 3600;
        if (!out.jwt.empty() && !out.obf_token.empty()) return Reply::Ok;
        message = "The sign-in service sent an unexpected reply.";
        return Reply::Error;
    }
    if (status == 409) {
        if (message.empty()) message = "Zoom has no join token for you yet.";
        return Reply::Wait;
    }
    if (status == 401) {
        if (message.empty()) message = "Your Zoom sign-in has expired. Sign in with Zoom again.";
        return Reply::SignedOut;
    }
    if (message.empty()) message = "The sign-in service answered with HTTP " + std::to_string(status) + ".";
    return Reply::Error;
}

std::string serialize(const SavedUser &u)
{
    return "refresh_token=" + u.refresh_token + "\nservice=" + u.service + "\nsaved_at=" + std::to_string(u.saved_at) +
           "\n";
}

bool parse(const std::string &text, SavedUser &u)
{
    u = SavedUser{};
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "refresh_token") u.refresh_token = v;
        else if (k == "service") u.service = v;
        else if (k == "saved_at") u.saved_at = std::strtoll(v.c_str(), nullptr, 10);
    }
    return !u.refresh_token.empty();
}

} // namespace user_auth
