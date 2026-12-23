#pragma once
#include <cstdint>
#include <string>

// Builds the Zoom Meeting SDK auth JWT (HS256) from the app's Client ID + secret.
// Portable (no OpenSSL / BCrypt) so it can be unit-tested on any OS.
namespace jwt {
std::string sha256_hex(const std::string &data);                       // for tests
std::string sha256_raw(const std::string &data);                       // raw 32 bytes
std::string hmac_sha256(const std::string &key, const std::string &msg); // raw 32 bytes
std::string base64url(const std::string &bytes);

// iat = issued-at (unix seconds). Token is valid for ttl_seconds (Zoom: 1800..172800).
std::string make_sdk_jwt(const std::string &client_id, const std::string &client_secret,
                         int64_t iat, int64_t ttl_seconds = 7200);
} // namespace jwt
