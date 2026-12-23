#pragma once
// Tiny timestamped logger: console + logs/SimpleSpeakerFeed.log next to the exe.
#include <string>

namespace logx {
void open(const std::string &path);          // call once at startup (optional)
void info(const std::string &msg);
void warn(const std::string &msg);
void error(const std::string &msg);

// Status lines for the settings window, which runs the bot as a child process
// and reads its output: "@@key<TAB>code<TAB>text" on stdout (not in the log file).
// Off unless enable_status(true); repeating the same key/code/text prints nothing.
//   key "meeting": code = signing_in | joining | connecting | waiting_host | waiting_room |
//                         in_meeting | waiting_permission | live | reconnecting | leaving |
//                         ended | failed | test
//   key "speaker": text = what the NDI feed is showing right now
void enable_status(bool on);
void status(const std::string &key, const std::string &code, const std::string &text);
}
