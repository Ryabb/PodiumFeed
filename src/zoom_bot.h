#pragma once
// Zoom Meeting SDK glue (Windows only). Joins a meeting, follows the active
// speaker, and hands their video (and the meeting audio) to NdiSender.
//
// Threading: SDK callbacks that arrive on the main (message-pump) thread only
// set flags; all SDK calls that change state happen in tick(). Raw video/audio
// callbacks may arrive on other threads and only touch NdiSender, AudioLevels
// and atomics.
#include "audio_levels.h"
#include "chat_presenter.h"
#include "config.h"
#include "idle_frame.h"
#include "ndi_sender.h"
#include "sign_in.h"
#include "speaker_card.h"
#include "speaker_director.h"
#include "zoom_sdk_includes.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class ZoomBot : public ZOOMSDK::IAuthServiceEvent,
                public ZOOMSDK::IMeetingServiceEvent,
                public ZOOMSDK::IMeetingRecordingCtrlEvent,
                public ZOOMSDK::IMeetingChatCtrlEvent,
                public ZOOMSDK::IZoomSDKRendererDelegate,
                public ZOOMSDK::IZoomSDKAudioRawDataDelegate {
public:
    // chat_ndi: the second NDI source for CHAT=source (nullptr otherwise).
    ZoomBot(const Config &cfg, NdiSender &ndi, NdiSender *chat_ndi = nullptr);
    ~ZoomBot() override;

    // Get the Meeting SDK JWT and the on-behalf token from the sign-in service (signed-in
    // Zoom user) instead of making the JWT from the .env Client ID/Secret. Call before start().
    void use_sign_in(std::shared_ptr<sign_in::Client> client) { m_signin = std::move(client); }
    // Init the SDK and authenticate; joining starts automatically after auth.
    bool start(const std::string &meeting_id, const std::string &passcode, std::string &error);
    // Call often (every ~15 ms) from the main thread, which also pumps Windows messages.
    void tick(int64_t now_ms);
    void set_idle_frame(BgraImage f) { m_idle = std::move(f); }
    void leave();                 // ask Zoom to leave; finished() becomes true when done
    void shutdown();              // release the SDK (call after the message loop ends)

    bool finished() const { return m_finished; }
    int exit_code() const { return m_exit_code; }

    // ---- IAuthServiceEvent
    void onAuthenticationReturn(ZOOMSDK::AuthResult ret) override;
    void onLoginReturnWithReason(ZOOMSDK::LOGINSTATUS, ZOOMSDK::IAccountInfo *, ZOOMSDK::LoginFailReason) override {}
    void onLogout() override {}
    void onZoomIdentityExpired() override { m_reauth = true; }
    void onZoomAuthIdentityExpired() override { m_reauth = true; }
#if defined(WIN32)
    void onNotificationServiceStatus(ZOOMSDK::SDKNotificationServiceStatus, ZOOMSDK::SDKNotificationServiceError) override {}
#endif

    // ---- IMeetingServiceEvent
    void onMeetingStatusChanged(ZOOMSDK::MeetingStatus status, int iResult = 0) override;
    void onMeetingStatisticsWarningNotification(ZOOMSDK::StatisticsWarningType) override {}
    void onMeetingParameterNotification(const ZOOMSDK::MeetingParameter *) override {}
    void onSuspendParticipantsActivities() override {}
    void onAICompanionActiveChangeNotice(bool) override {}
    void onMeetingTopicChanged(const zchar_t *) override {}
    void onMeetingFullToWatchLiveStream(const zchar_t *) override {}
    void onUserNetworkStatusChanged(ZOOMSDK::MeetingComponentType, ZOOMSDK::ConnectionQuality, unsigned int, bool) override {}
#if defined(WIN32)
    void onAppSignalPanelUpdated(ZOOMSDK::IMeetingAppSignalHandler *) override {}
#endif

    // ---- IMeetingRecordingCtrlEvent (recording permission = raw video access)
    void onRecordingStatus(ZOOMSDK::RecordingStatus) override {}
    void onCloudRecordingStatus(ZOOMSDK::RecordingStatus) override {}
    void onRecordPrivilegeChanged(bool can_record) override;
    void onLocalRecordingPrivilegeRequestStatus(ZOOMSDK::RequestLocalRecordingStatus status) override;
    void onRequestCloudRecordingResponse(ZOOMSDK::RequestStartCloudRecordingStatus) override {}
    void onLocalRecordingPrivilegeRequested(ZOOMSDK::IRequestLocalRecordingPrivilegeHandler *) override {}
    void onStartCloudRecordingRequested(ZOOMSDK::IRequestStartCloudRecordingHandler *) override {}
#if defined(WIN32)
    void onRecording2MP4Done(bool, int, const zchar_t *) override {}
    void onRecording2MP4Processing(int) override {}
    void onCustomizedLocalRecordingSourceNotification(ZOOMSDK::ICustomizedLocalRecordingLayoutHelper *) override {}
#endif
    void onCloudRecordingStorageFull(time_t) override {}
    void onEnableAndStartSmartRecordingRequested(ZOOMSDK::IRequestEnableAndStartSmartRecordingHandler *) override {}
    void onSmartRecordingEnableActionCallback(ZOOMSDK::ISmartRecordingEnableActionHandler *) override {}

    // ---- IMeetingChatCtrlEvent (CHAT=source|overlay). Copies the message and queues it for tick().
    void onChatMsgNotification(ZOOMSDK::IChatMsgInfo *msg, const zchar_t *content = nullptr) override;
    void onChatStatusChangedNotification(ZOOMSDK::ChatStatus *status) override;
    void onChatMsgDeleteNotification(const zchar_t *msg_id, ZOOMSDK::SDKChatMessageDeleteType by) override;
    void onChatMessageEditNotification(ZOOMSDK::IChatMsgInfo *msg) override;
    void onShareMeetingChatStatusChanged(bool) override {}
    void onFileSendStart(ZOOMSDK::ISDKFileSender *) override {}
    void onFileReceived(ZOOMSDK::ISDKFileReceiver *) override {}
    void onFileTransferProgress(ZOOMSDK::SDKFileTransferInfo *) override {}

    // ---- IZoomSDKRendererDelegate (active speaker video)
    void onRawDataFrameReceived(YUVRawDataI420 *data) override;
    void onRawDataStatusChanged(RawDataStatus status) override;
    void onRendererBeDestroyed() override;
    void onShareCursorDataReceived(ZoomSDKShareCursorData) override {}   // SDK 7.2+

    // ---- IZoomSDKAudioRawDataDelegate
    void onMixedAudioRawDataReceived(AudioRawData *data) override;
    void onOneWayAudioRawDataReceived(AudioRawData *data, uint32_t user_id) override;
    void onShareAudioRawDataReceived(AudioRawData *, uint32_t) override {}
    void onOneWayInterpreterAudioRawDataReceived(AudioRawData *, const zchar_t *) override {}

private:
    bool authenticate(std::string &error);
    void apply_settings();
    void join();
    void try_start_raw(int64_t now_ms);
    void stop_raw();
    void ensure_audio(int64_t now_ms);
    void switch_to(uint32_t user_id, int64_t now_ms);
    void set_video_blocked(bool blocked);
    void keep_video_subscribed(int64_t now_ms);
    void follow_speaker(int64_t now_ms);
    void send_fill_frame(int64_t now_ms);
    bool eligible(uint32_t user_id);
    ZOOMSDK::IUserInfo *user(uint32_t user_id);
    bool camera_on(uint32_t user_id);
    std::string user_name(uint32_t user_id);
    void speaker_status(const char *kind, uint32_t id);
    std::string m_status_kind;       // last speaker status sent (settings window)
    uint32_t m_status_id = 0;
    const BgraImage &card_for(uint32_t user_id, int64_t now_ms);
    void finish(int code);

    // Credentials from the sign-in service (use_sign_in). One request at a time runs on its
    // own thread; tick() picks up the answer.
    enum class FetchFor { None, Auth, Join, Renew };
    struct Fetch {
        std::mutex m;
        bool done = false;
        user_auth::Reply reply = user_auth::Reply::Error;
        user_auth::JoinTokens tokens;
        std::string message;
    };
    void signin_tick(int64_t now_ms);
    void signin_answer(const Fetch &f, int64_t now_ms);
    void fetch_later(FetchFor what, int64_t at_ms);
    void wait_for_user(FetchFor what, int64_t now_ms);   // retry, backing off; gives up after 30 min
    std::shared_ptr<sign_in::Client> m_signin;
    std::shared_ptr<Fetch> m_fetch;      // the request in flight, or null
    FetchFor m_fetch_for = FetchFor::None;
    int64_t m_fetch_at_ms = 0;
    std::string m_signin_note;           // last wait/error message logged (logged once)
    int m_obf_retries = 0;
    int64_t m_wait_since_ms = 0;         // waiting for the signed-in user to join (0 = not)
    int64_t m_error_since_ms = 0;        // the service has been failing since (0 = fine)
    int m_error_count = 0;

    // Chat pop-ups.
    struct ChatEvent {
        enum Kind { New, Edit, Delete } kind = New;
        std::string id, sender, text;
        uint32_t sender_id = 0;
        bool to_private = false;
        int64_t sent = 0;            // Zoom's timestamp (seconds, as given by GetTimeStamp)
        int64_t at_ms = 0;
    };
    static bool read_chat(ZOOMSDK::IChatMsgInfo *msg, ChatEvent &e);
    void queue_chat(ChatEvent e);
    void hook_chat();
    void chat_tick(int64_t now_ms);
    std::string avatar_path(uint32_t user_id, bool request);
    BgraImage chat_avatar(uint32_t user_id);

    const Config &m_cfg;
    NdiSender &m_ndi;
    AudioLevels m_levels;
    SpeakerDirector m_director;

    ZOOMSDK::IAuthService *m_auth = nullptr;
    ZOOMSDK::IMeetingService *m_meeting = nullptr;
    ZOOMSDK::ISettingService *m_settings = nullptr;
    ZOOMSDK::IZoomSDKRenderer *m_renderer = nullptr;
    ZOOMSDK::IMeetingRecordingController *m_rec = nullptr;

    // Strings handed to the SDK must outlive the async calls.
    std::wstring m_w_jwt, m_w_name, m_w_pass, m_w_zak, m_w_obf;
    uint64_t m_meeting_number = 0;
    bool m_joined_once = false;

    bool m_in_meeting = false;
    bool m_raw_started = false;
    bool m_audio_subscribed = false;
    bool m_privilege_requested = false;   // asked the host this session (we ask only once)
    bool m_permission_declined = false;   // host said no / didn't answer / took it away
    bool m_request_fail_logged = false;
    std::atomic<bool> m_self_unsub{false};
    int64_t m_next_raw_try_ms = 0;
    int64_t m_next_request_ms = 0;
    int64_t m_next_wait_log_ms = 0;
    int64_t m_next_audio_try_ms = 0;
    uint32_t m_my_id = 0;
    uint32_t m_showing = 0;
    std::atomic<int64_t> m_last_frame_ms{0};
    std::atomic<bool> m_frame_full_range{false};
    int64_t m_last_black_ms = 0;
    BgraImage m_idle;
    bool m_idle_logged = false;

    // Video subscription for m_showing (camera-off speakers subscribe once their camera comes on).
    bool m_subscribed = false;
    bool m_sub_fail_logged = false;
    int64_t m_subscribed_ms = 0;
    int64_t m_next_sub_try_ms = 0;
    int64_t m_shown_since_ms = 0;     // when we cut to m_showing
    int64_t m_resub_wait_ms = 3000;   // camera on but no frames: re-subscribe after this (backs off to 30 s)
    bool m_no_video_logged = false;

    // Camera-off cards (NO_CAMERA=picture).
    struct Card {
        std::string name, avatar_path;
        bool avatar_ok = false;
        int tries = 0;
        int64_t retry_ms = 0;
        BgraImage frame;
    };
    std::map<uint32_t, Card> m_cards;
    std::set<uint32_t> m_avatar_requested;
    uint32_t m_card_shown = 0;        // whose card is on screen (0 = none)
    bool m_sent_card = false;         // a card went out (hold mode keeps it)
    bool m_video_blocked = false;     // raw frames are dropped while a camera-off card is up
    bool m_text_fail_logged = false;

    ChatPresenter m_chat;
    ZOOMSDK::IMeetingChatController *m_chat_ctrl = nullptr;
    bool m_chat_announced = false;
    bool m_chat_was_off = false;
    std::mutex m_chat_mtx;
    std::vector<ChatEvent> m_chat_in;          // from the callbacks (guarded by m_chat_mtx)
    std::deque<ChatEvent> m_chat_wait;         // new messages waiting (<= 1 s) for the sender's picture
    std::map<std::string, BgraImage> m_chat_avatars;   // loaded pictures by file path
    std::map<uint32_t, int64_t> m_chat_pic_asked;      // when we asked Zoom for a sender's picture
    int m_chat_old_skipped = 0;
    int64_t m_chat_hooked_ms = 0;
    bool m_chat_clock_logged = false;
    std::atomic<int> m_chat_off{-1};           // chat turned off in the meeting (1) / on (0), from the callback

    // Flags set by SDK callbacks, handled in tick().
    std::atomic<bool> m_reauth{false};
    std::atomic<bool> m_privilege_lost{false};
    std::atomic<bool> m_privilege_retry{false};
    std::atomic<bool> m_renderer_gone{false};

    bool m_leaving = false;
    bool m_finished = false;
    int m_exit_code = 0;
};
