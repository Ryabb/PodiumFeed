#pragma once
// "Sign in with Zoom" through the SimpleSpeaker Feed sign-in service (service/worker.js),
// so installs don't need their own Zoom app Client ID / Secret. Portable helpers only;
// the Windows networking, browser and storage live in sign_in.cpp.
//
// Flow:
//   1. The app listens on http://127.0.0.1:47123 and opens the browser at
//      <service>/v1/login?state=..&code_challenge=.. (PKCE S256).
//   2. The service sends the browser to Zoom's "Allow" page; Zoom sends it back to the
//      redirect page (the site's callback/), which forwards code + state to the app.
//   3. The app swaps the code for tokens (<service>/v1/token) and saves the refresh
//      token, encrypted for the Windows user (DPAPI).
//   4. Each join: <service>/v1/refresh, then <service>/v1/join gives the Meeting SDK JWT
//      and the on-behalf (OBF) token for that meeting.
#include <cstdint>
#include <string>

namespace user_auth {

constexpr int kCallbackPort = 47123;   // fixed: the site's callback page forwards here

// PKCE S256: base64url(sha256(verifier)).
std::string pkce_challenge(const std::string &verifier);

// Percent-encode for URLs / form bodies (RFC 3986 unreserved chars kept).
std::string url_encode(const std::string &s);

// "https://x.workers.dev/" -> "https://x.workers.dev". Empty if it isn't an https URL
// (plain http is allowed only for 127.0.0.1 / localhost, for tests).
std::string normalize_service_url(const std::string &url);

struct Url {
    bool https = true;
    std::string host;
    int port = 443;
    std::string path = "/";   // path + query
};
bool split_url(const std::string &url, Url &out);

std::string login_url(const std::string &service, const std::string &code_challenge, const std::string &state);
std::string token_body(const std::string &code, const std::string &verifier);
std::string refresh_body(const std::string &refresh_token);
std::string join_body(uint64_t meeting_number);

// Value of `key` in the query string of a URL or HTTP request line
// ("GET /callback?code=abc&state=x HTTP/1.1"). Percent-decoded. Empty if absent.
std::string query_param(const std::string &url_or_request_line, const std::string &key);

// Path of an HTTP request line ("GET /callback?x=1 HTTP/1.1" -> "/callback").
std::string request_path(const std::string &request_line);

// What arrived on the local callback port.
enum class Callback { Ignore, Code, Denied, BadState };
// request_line: the first line of the HTTP request. On Code, `code` is filled.
Callback check_callback(const std::string &request_line, const std::string &expected_state, std::string &code);
// The small page the browser shows after the app got (or didn't get) the sign-in.
std::string callback_page(bool ok, const std::string &message);

// Minimal JSON readers for flat responses: top-level "key":"string" / number.
std::string json_string(const std::string &json, const std::string &key);
bool json_number(const std::string &json, const std::string &key, int64_t &out);

// Replies from the service.
enum class Reply { Ok, Wait, SignedOut, Error };
struct Tokens {
    std::string access_token, refresh_token;
    int64_t expires_in = 0;
};
// /v1/token and /v1/refresh.
Reply parse_token_reply(int status, const std::string &body, Tokens &out, std::string &message);
struct JoinTokens {
    std::string jwt, obf_token;
    int64_t jwt_expires_in = 0;
};
// /v1/join. Wait = Zoom has no join token yet (usually: you aren't in the meeting yet).
Reply parse_join_reply(int status, const std::string &body, JoinTokens &out, std::string &message);

// What we keep on disk (encrypted on Windows). Simple key=value lines.
struct SavedUser {
    std::string refresh_token;
    std::string service;   // the service that issued it (another service can't use it)
    int64_t saved_at = 0;  // unix seconds of the last refresh (Zoom drops it after 90 unused days)
};
std::string serialize(const SavedUser &u);
bool parse(const std::string &text, SavedUser &u);

} // namespace user_auth
