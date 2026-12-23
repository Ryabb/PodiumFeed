// SimpleSpeakerFeed: joins a Zoom meeting and sends the active speaker as an NDI source.
//
//   SimpleSpeakerFeed.exe                      (double-click) settings window
//   SimpleSpeakerFeed.exe <meeting id> [passcode]
//   SimpleSpeakerFeed.exe --test-pattern [seconds]
#include "platform.h"
#include "chat_presenter.h"
#include "config.h"
#include "log.h"
#include "ndi_sender.h"
#include "settings_window.h"
#include "test_pattern.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#if defined(ZSN_WIN)
#include "zoom_bot.h"
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {
std::atomic<bool> g_stop{false};

#if defined(ZSN_WIN)
HANDLE g_exited = nullptr;   // signalled by main() once the bot has left and cleaned up
std::atomic<bool> g_bot_running{false};

BOOL WINAPI on_ctrl(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_stop = true;
        return TRUE;
    }
    if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        // Windows kills the process as soon as we return, so give main() time
        // to leave the meeting first (Windows allows ~5 s).
        g_stop = true;
        if (g_exited && g_bot_running) WaitForSingleObject(g_exited, 4500);
        return TRUE;
    }
    return FALSE;
}
#else
void on_signal(int) { g_stop = true; }
#endif

fs::path exe_dir(const char *argv0)
{
#if defined(ZSN_WIN)
    wchar_t buf[MAX_PATH * 2] = {};   // wide: the folder name may not fit the ANSI code page
    if (GetModuleFileNameW(nullptr, buf, MAX_PATH * 2) > 0) return fs::path(buf).parent_path();
#endif
    std::error_code ec;
    const fs::path p = fs::absolute(argv0, ec);
    return ec ? fs::current_path() : p.parent_path();
}

int64_t now_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void usage()
{
    std::cout <<
        "SimpleSpeakerFeed - sends the Zoom active speaker as an NDI source\n\n"
        "  SimpleSpeakerFeed                           settings window (also: double-click the exe)\n"
        "  SimpleSpeakerFeed <meeting id> [passcode]   join a meeting\n"
        "  SimpleSpeakerFeed --test-pattern [seconds]  send colour bars + tone (no Zoom)\n"
        "  SimpleSpeakerFeed --help\n\n"
        "Settings come from .env next to the exe (see .env.example).\n"
        "Press Ctrl+C to leave the meeting and exit.\n";
}

// Sample chat for --test-pattern with CHAT=source|overlay (no Zoom needed).
struct DemoChat {
    const char *name, *text;
    bool phone;
};
const DemoChat kDemoChat[] = {
    {"Alex Morgan", "Good morning everyone! Can you all hear me OK?", false},
    {"Sam Example (he/him)", "Yes, loud and clear.", false},
    {"Main Office - Conference Room",
     "Reminder: the board packet is in the shared drive under Meetings > 2026 > December. Please read sections "
     "two and three before Thursday, and send any questions to the office so we can collect them before the "
     "meeting starts. This sentence keeps going to check that long messages are cut off neatly.",
     false},
    {"+1 412-555-0100", "Dialed in from the car, sorry for the noise", true},
    {"Jos\xC3\xA9 Mart\xC3\xADnez", "Thanks! \xF0\x9F\x91\x8D\xF0\x9F\x8E\x89 Great work on the summer "
     "program\nSecond line after a line break", false},
    {"A", "ok", false},
    {"Pat", "https://www.example.org/a-very-long-link-without-any-spaces-to-check-that-it-wraps-properly/index.html", false},
};

int run_test_pattern(NdiSender &ndi, ChatPresenter &chat, int seconds)
{
    logx::info("Sending test pattern. Add the NDI source in OBS to check it. Ctrl+C to stop.");
    logx::status("meeting", "test", "Sending the test pattern (no meeting)");
    logx::status("speaker", "test", "Test pattern");
    if (chat.enabled()) logx::info("Sample chat messages every 3 s.");
    int64_t next_chat = now_ms() + 1000;
    size_t chat_i = 0;
    I420Image img;
    std::vector<int16_t> pcm;
    double phase = 0.0;
    const int64_t start = now_ms();
    int64_t next_log = start;
    for (int frame = 0; !g_stop; ++frame) {
        const int64_t t = now_ms();
        if (seconds > 0 && t - start >= seconds * 1000LL) break;
        render_test_pattern(img, 1280, 720, frame);
        ndi.send_i420(img.width, img.height, img.y.data(), img.width, img.u.data(), img.width / 2,
                      img.v.data(), img.width / 2);
        render_tone(pcm, 1600, 48000, phase);   // 1600 samples = 1/30 s
        ndi.send_audio_s16(pcm.data(), 1600, 2, 48000);
        if (chat.enabled()) {
            if (t >= next_chat) {
                const DemoChat &m = kDemoChat[chat_i % (sizeof kDemoChat / sizeof kDemoChat[0])];
                chat.add("demo" + std::to_string(chat_i), m.name, m.text, BgraImage{}, m.phone, t);
                logx::info(std::string("Chat from ") + m.name + ": " + chat_log_text(m.text));
                ++chat_i;
                next_chat = t + 3000;
            }
            chat.tick(t);
        }
        if (t >= next_log) {
            logx::info("Test pattern running, " + std::to_string(ndi.connections()) + " receiver(s) connected.");
            next_log = t + 5000;
        }
        const int64_t due = start + (frame + 1) * 1000LL / 30;
        const int64_t wait = due - now_ms();
        if (wait > 0) std::this_thread::sleep_for(std::chrono::milliseconds(wait));
    }
    logx::info("Test pattern stopped.");
    return 0;
}
} // namespace

// The settings window runs the bot as a child process with --from-window: the
// bot then prints status lines and leaves the meeting when its stdin says
// "stop" or closes (also when the window is closed or killed).
void watch_stdin_for_stop()
{
    std::thread([] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == "stop") break;
        }
        logx::info("Stop requested by the settings window.");
        g_stop = true;
    }).detach();
}

namespace {
int run(int argc, char **argv)
{
    std::string meeting_id, passcode;
    bool test_pattern = false, window = argc == 1, window_asked = false, from_window = false;
    int test_seconds = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-h" || a == "/?") { usage(); return 0; }
        if (a == "--window") {
            window = window_asked = true;
        } else if (a == "--from-window") {
            from_window = true;
        } else if (a == "--test-pattern") {
            test_pattern = true;
            if (i + 1 < argc && std::isdigit(static_cast<unsigned char>(argv[i + 1][0])))
                test_seconds = std::atoi(argv[++i]);
        } else if (meeting_id.empty()) {
            meeting_id = a;
        } else if (passcode.empty()) {
            passcode = a;
        }
    }

    const fs::path dir = exe_dir(argv[0]);
    if (window) {
#if defined(ZSN_WIN) && !defined(ZSN_FAKE_WIN32)
        if (!window_asked && relaunch_without_console()) return 0;   // double-clicked: no console window
#endif
        (void)window_asked;
        return run_settings_window(dir.u8string());
    }
    std::error_code ec;
    fs::create_directories(dir / "logs", ec);
    logx::open((dir / "logs" / "SimpleSpeakerFeed.log").string());

#if defined(ZSN_WIN)
    SetConsoleOutputCP(CP_UTF8);   // participant names can be non-ASCII
    g_exited = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(on_ctrl, TRUE);
#else
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#endif

    // Settings: .env next to the exe, else in the current folder.
    Config cfg;
    std::string env_text;
    fs::path env_path = dir / ".env";
    auto read_path = [&env_text](const fs::path &p) {   // (fs::path: wide on Windows)
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        std::ostringstream ss;
        ss << f.rdbuf();
        env_text = ss.str();
        return true;
    };
    if (!read_path(env_path)) {
        env_path = fs::current_path() / ".env";
        read_path(env_path);
    }
    const std::string problems = cfg.apply(parse_env(env_text));
    if (!problems.empty()) logx::warn(problems);

    auto fail = [](const std::string &msg) {
        logx::error(msg);
        logx::status("meeting", "failed", msg);
        return 1;
    };
    if (from_window) {
        logx::enable_status(true);
        watch_stdin_for_stop();
        if (!test_pattern && meeting_id.empty()) {
            meeting_id = cfg.meeting_id;
            passcode = cfg.meeting_passcode;
        }
    }

    if (!test_pattern) {
        if (meeting_id.empty()) {
            if (from_window) return fail("Enter a meeting ID.");
            usage();
            return 1;
        }
        const std::string id = normalize_meeting_id(meeting_id);
        if (id.empty()) return fail("\"" + meeting_id + "\" doesn't look like a Zoom meeting ID.");
        meeting_id = id;
        if (cfg.client_id.empty() || cfg.client_secret.empty())
            return fail("Set ZOOM_SDK_CLIENT_ID and ZOOM_SDK_CLIENT_SECRET in " + (dir / ".env").string());
    }

    NdiSender ndi;
    std::string err;
    if (!ndi.open(cfg.ndi_name, err)) return fail(err);
    logx::info("NDI source \"" + cfg.ndi_name + "\" is live.");
    NdiSender chat_ndi;   // CHAT=source: the chat pop-ups as their own source
    if (cfg.chat_mode == ChatMode::Source) {
        if (chat_ndi.open(cfg.chat_ndi_name, err))
            logx::info("NDI source \"" + cfg.chat_ndi_name + "\" is live (chat pop-ups).");
        else
            logx::warn(err + " Chat pop-ups are off.");
    }
    NdiSender *chat_out = chat_ndi.is_open() ? &chat_ndi : nullptr;

    if (test_pattern) {
        int code = 0;
        {
            ChatPresenter chat(cfg, ndi, chat_out);
            code = run_test_pattern(ndi, chat, test_seconds);
        }
        chat_ndi.close();
        return code;
    }

#if defined(ZSN_WIN)
    ZoomBot bot(cfg, ndi, chat_out);
    {
        int ow = 0, oh = 0;
        output_size(cfg.resolution, ow, oh);
        BgraImage src;
        if (cfg.idle_mode == IdleMode::Image) {
            fs::path img = fs::u8path(cfg.idle_image);
            if (img.is_relative()) img = dir / img;
            std::string ierr;
            if (load_image(img.u8string(), src, ierr))
                logx::info("Idle image: " + img.u8string() + " (" + std::to_string(src.width) + "x" +
                           std::to_string(src.height) + ")");
            else
                logx::warn(ierr + ". Using black instead.");
        }
        // Hold mode still starts on black until the first speaker appears.
        const IdleMode m = cfg.idle_mode == IdleMode::Hold ? IdleMode::Black : cfg.idle_mode;
        bot.set_idle_frame(make_idle_frame(m, ow, oh, src));
    }
    if (!bot.start(meeting_id, passcode, err)) {
        fail(err);
        bot.shutdown();
        return 2;
    }
    g_bot_running = true;

    bool leave_sent = false;
    int64_t leave_deadline = 0;
    int64_t next_stop_check = 0;
    const fs::path stop_file = dir / "STOP";   // create this file to make the bot leave (used by scripts)
    fs::remove(stop_file, ec);
    while (!bot.finished()) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        const int64_t t = static_cast<int64_t>(GetTickCount64());
        bot.tick(t);
        if (t >= next_stop_check) {
            next_stop_check = t + 1000;
            if (fs::exists(stop_file, ec)) {
                fs::remove(stop_file, ec);
                logx::info("STOP file found.");
                g_stop = true;
            }
        }
        if (g_stop && !leave_sent) {
            leave_sent = true;
            leave_deadline = t + 4000;   // stay inside Windows' ~5 s close window
            bot.leave();
        }
        if (leave_sent && t > leave_deadline) break;   // don't hang if Zoom never confirms
    }
    const int code = bot.exit_code();
    bot.shutdown();
    chat_ndi.close();
    ndi.close();
    logx::info("Exited.");
    if (g_exited) SetEvent(g_exited);
    // The Zoom SDK can leave threads behind that keep the process from exiting
    // normally (seen on Server 2025), so end it directly once cleanup is done.
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    return code;
#else
    logx::error("Joining Zoom is only supported on Windows. Use --test-pattern here.");
    return 1;
#endif
}
} // namespace

int main(int argc, char **argv)
{
    const int code = run(argc, argv);
#if defined(ZSN_WIN) && !defined(ZSN_FAKE_WIN32)
    // A normal exit runs the Zoom SDK DLLs' shutdown code, which aborts
    // (0xC0000409 in ucrtbase) when the SDK was never initialised or is already
    // cleaned up. Everything of ours is written and closed by now, so end directly:
    // the settings window then sees the real exit code.
    std::cout.flush();
    std::cerr.flush();
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
#endif
    return code;
}
