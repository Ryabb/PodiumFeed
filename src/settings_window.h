#pragma once
// The settings window shown when SimpleSpeakerFeed.exe is started without
// arguments (double-click). It edits the .env next to the exe (all settings
// except the SDK key/secret), then runs the bot as a child process
// ("SimpleSpeakerFeed.exe --from-window") and shows its status and log.
#include <string>

// Runs the window until it is closed. Returns the process exit code.
int run_settings_window(const std::string &exe_dir_utf8);

// Started from Explorer (the process owns a fresh console window): start a
// copy without a console that shows the window, so no black console window
// stays open. False if started from a terminal (or the copy didn't start).
bool relaunch_without_console();
