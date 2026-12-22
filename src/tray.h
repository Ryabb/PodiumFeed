#pragma once
// Notification-area (tray) icon for the settings window. Windows only.
//
//   - The icon colour follows the bot: none = not running, amber = joining /
//     waiting, green = live, red = error. Hovering shows the status.
//   - Left click: a small status pop-up (who the feed is showing, or the status,
//     with Open and Leave buttons); clicking the pop-up opens the window.
//   - Right click: Open / Stop / Exit, sent to the owner as WM_COMMAND.
//   - notify_error(): the pop-up appears by itself with the error (for 15 s,
//     without taking the focus); clicking it opens the window.
#if defined(_WIN32)

#include "ui_model.h"

#include <windows.h>

#include <string>

namespace tray {

// Commands sent to the owner window as WM_COMMAND (LOWORD(wParam)).
constexpr int CMD_OPEN = 3001;   // restore and focus the window
constexpr int CMD_STOP = 3002;   // stop the bot / leave the meeting
constexpr int CMD_EXIT = 3003;   // close the program (same as closing the window)

// What the icon and the pop-up show.
struct View {
    ui::Phase phase = ui::Phase::Idle;
    std::wstring status;          // "Not running", "Waiting for the host to start the meeting", ...
    std::wstring title;           // pop-up headline: who the feed shows, or the status
    std::wstring meta;            // small line under it ("Meeting 812 3456 7890 · 0:42:10")
    std::string name, initials;   // the avatar (initials empty = a symbol instead)
    bool running = false, test_run = false;
};

// Adds the icon. `owner` receives the icon's messages (pass them to handle()).
bool create(HWND owner);
void destroy();

void update(const View &v);
void set_dark(bool dark);   // pop-up colours

// Shows the error pop-up above the tray icon. False if it couldn't be shown.
bool notify_error(const std::wstring &text);

// Call at the top of the owner's window procedure. True = handled (return `result`).
bool handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT &result);

// For development screenshots: shows the pop-up at `where` (screen pixels) and returns it.
HWND show_popup_at(POINT where);

} // namespace tray

#endif
