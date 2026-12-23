#pragma once
// "Sign in with Zoom" on Windows: the browser + a local callback port, the sign-in
// service over HTTPS (WinHTTP), and the saved sign-in (DPAPI). Flow: see user_auth.h.
#include "user_auth.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace sign_in {

// The service built into this exe (CMake -DSIGN_IN_SERVICE_URL=...), or "".
std::string built_in_service();
// The service this install uses: SIGN_IN_SERVICE from .env if set ("off" = none),
// else the built-in one. "" = none, so the .env Client ID/Secret are needed.
std::string service_url(const std::string &env_value);

// The saved sign-in: %LOCALAPPDATA%\SimpleSpeaker Feed\zoom-sign-in.dat, encrypted with
// DPAPI for the current Windows user (so it works when the app is in Program Files too).
std::string storage_path();   // UTF-8
bool load(user_auth::SavedUser &out);
bool save(const user_auth::SavedUser &u, std::string &error);
void forget();
bool is_signed_in(const std::string &service);

struct Options {
    bool open_browser = true;
    std::function<void(const std::string &url)> on_url;   // the sign-in link (e.g. to print it)
    const std::atomic<bool> *cancel = nullptr;
    int timeout_s = 300;
};
// Interactive sign-in. Blocks until the browser comes back, `cancel` or the timeout.
bool sign_in(const std::string &service, const Options &opt, std::string &error);

// Join credentials, one call per join attempt. Thread-safe, never logs (it runs on a
// helper thread): on Ok, `message` may carry a warning to log. Keeps the access token in
// memory and saves each new refresh token (Zoom replaces it on every refresh).
class Client {
public:
    explicit Client(std::string service) : m_service(std::move(service)) {}
    user_auth::Reply join_tokens(uint64_t meeting_number, user_auth::JoinTokens &out, std::string &message);
    const std::string &service() const { return m_service; }

private:
    user_auth::Reply refresh(std::string &message, std::string &warning);
    std::mutex m_mutex;
    std::string m_service, m_access, m_refresh;   // m_refresh: the newest, even if saving it failed
    std::string m_used_refresh;                    // the one we last swapped for m_refresh
    int64_t m_access_until = 0;                    // unix seconds
};

// POST a form. Returns the HTTP status, or 0 with `error` set when there was no answer.
int post_form(const std::string &url, const std::string &body, const std::string &bearer, std::string &reply,
              std::string &error);

} // namespace sign_in
