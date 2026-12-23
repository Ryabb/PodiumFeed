#pragma once
#include "idle_frame.h"
#include <map>
#include <string>

enum class NoCamera { Picture, Skip };
enum class ChatMode { Off, Source, Overlay };

// Settings read from a .env file (KEY=value lines). See .env.example.
struct Config {
    std::string client_id;          // ZOOM_SDK_CLIENT_ID
    std::string client_secret;      // ZOOM_SDK_CLIENT_SECRET
    std::string zak;                // ZOOM_ZAK (optional)
    std::string obf_token;          // ZOOM_OBF_TOKEN (optional, meetings on other accounts)
    // SIGN_IN_SERVICE: the "Sign in with Zoom" service, used when there's no Client ID/Secret.
    // Empty = the one built into the exe (if any); "off" = never use one.
    std::string sign_in_service;
    std::string meeting_id;         // MEETING_ID: meeting the settings window joins (saved there)
    std::string meeting_passcode;   // MEETING_PASSCODE
    std::string bot_name = "SimpleSpeaker Feed";
    std::string ndi_name = "ZOOM ACTIVE SPEAKER";
    int resolution = 720;           // 360 / 720 / 1080
    int switch_delay_ms = 600;      // someone must be the loudest this long before we cut to them
    int min_hold_ms = 2000;         // stay on a speaker at least this long
    double silence_db = -45.0;      // quieter than this counts as not talking
    // Someone talking with their camera off (NO_CAMERA=...): show their profile
    // picture card, or skip them and stay on / cut to someone with video.
    NoCamera no_camera = NoCamera::Picture;
    bool send_audio = true;         // send the meeting audio with the NDI feed
    // What to show when nobody is talking / nobody can be shown (IDLE=...).
    IdleMode idle_mode = IdleMode::Hold;
    std::string idle_image = "idle.png"; // IDLE_IMAGE, relative to the exe folder or absolute
    int idle_after_ms = 5000;       // IDLE_AFTER_MS: silence this long before going idle
    // Zoom chat pop-ups (CHAT=...): off, their own NDI source, or drawn on the speaker video.
    ChatMode chat_mode = ChatMode::Off;
    std::string chat_ndi_name = "ZOOM CHAT";   // CHAT_NDI_NAME (CHAT=source)
    int chat_show_ms = 12000;       // CHAT_SHOW_SECONDS: how long each message stays up
    int chat_max = 3;               // CHAT_MAX: messages on screen at once
    int chat_zoom = 100;            // CHAT_ZOOM: size of the pop-ups in percent (150 = 1.5x bigger)
    bool chat_private = true;       // CHAT_PRIVATE: also show messages sent privately to the bot
    // THEME: the settings window's colours: system (follow Windows), light or dark.
    std::string theme = "system";

    // Parse KEY=value text. Unknown keys are ignored; bad numbers keep defaults.
    // Returns a list of human-readable problems (empty = fine).
    std::string apply(const std::map<std::string, std::string> &kv);
};

// Parse .env text into key/value pairs. Supports comments (#), blank lines,
// optional "export ", and single/double-quoted values.
std::map<std::string, std::string> parse_env(const std::string &text);

// Read a file into a string. Returns false if it can't be opened.
bool read_file(const std::string &path, std::string &out);

// Strip spaces and dashes from a meeting ID ("123 4567 8901" -> "12345678901").
// Returns empty if anything else is left that isn't a digit.
std::string normalize_meeting_id(const std::string &raw);
