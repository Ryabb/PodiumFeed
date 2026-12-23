#include "zoom_bot.h"
#include "jwt.h"
#include "log.h"

#include <windows.h>
#include <algorithm>
#include <ctime>
#include <thread>

namespace {
std::wstring to_w(const std::string &s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}

std::string to_utf8(const wchar_t *w)
{
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    if (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

int64_t tick_ms() { return static_cast<int64_t>(GetTickCount64()); }

const char *auth_name(ZOOMSDK::AuthResult r)
{
    switch (r) {
    case ZOOMSDK::AUTHRET_SUCCESS: return "success";
    case ZOOMSDK::AUTHRET_KEYORSECRETEMPTY: return "Client ID or secret is empty";
    case ZOOMSDK::AUTHRET_KEYORSECRETWRONG: return "Client ID or secret is wrong";
    case ZOOMSDK::AUTHRET_ACCOUNTNOTSUPPORT: return "account does not support the SDK";
    case ZOOMSDK::AUTHRET_ACCOUNTNOTENABLESDK: return "Meeting SDK is not enabled on this app";
    case ZOOMSDK::AUTHRET_NETWORKISSUE: return "network problem";
    case ZOOMSDK::AUTHRET_CLIENT_INCOMPATIBLE: return "SDK version too old; download the current Meeting SDK";
    case ZOOMSDK::AUTHRET_JWTTOKENWRONG: return "JWT rejected (check the Client ID/secret and the PC clock)";
    default: return "unknown error";
    }
}

std::string fail_hint(int code)
{
    switch (code) {
    case ZOOMSDK::MEETING_FAIL_PASSWORD_ERR: return "wrong passcode";
    case ZOOMSDK::MEETING_FAIL_MEETING_NOT_EXIST: return "meeting ID not found";
    case ZOOMSDK::MEETING_FAIL_MEETING_NOT_START: return "meeting hasn't started";
    case ZOOMSDK::MEETING_FAIL_MEETING_OVER: return "meeting is over";
    case ZOOMSDK::MEETING_FAIL_MEETING_USER_FULL: return "meeting is full";
    case ZOOMSDK::MEETING_FAIL_CONFLOCKED: return "meeting is locked";
    case ZOOMSDK::MEETING_FAIL_ENFORCE_LOGIN: return "meeting requires signed-in users (set ZOOM_ZAK)";
    case ZOOMSDK::MEETING_FAIL_FORBID_TO_JOIN_INTERNAL_MEETING:
        return "meeting only allows internal users (set ZOOM_ZAK)";
    case ZOOMSDK::MEETING_FAIL_UNABLE_TO_JOIN_EXTERNAL_MEETING:
        return "meeting is hosted on a different Zoom account than the one that owns this SDK app "
               "(create the Marketplace app under the host's account, or publish it)";
    case ZOOMSDK::MEETING_FAIL_BLOCKED_BY_ACCOUNT_ADMIN: return "blocked by the Zoom account admin";
    case ZOOMSDK::MEETING_FAIL_APP_CAN_NOT_ANONYMOUS_JOIN_MEETING:
        return "Zoom requires a signed-in identity for this app (set ZOOM_ZAK or ZOOM_OBF_TOKEN)";
    default: return "see the Meeting SDK error codes on developers.zoom.us";
    }
}

// "12345678901" -> "123 4567 8901", the way Zoom writes meeting IDs.
std::string pretty_id(uint64_t n)
{
    const std::string s = std::to_string(n);
    if (s.size() == 11) return s.substr(0, 3) + " " + s.substr(3, 4) + " " + s.substr(7);
    if (s.size() == 10 || s.size() == 9) return s.substr(0, 3) + " " + s.substr(3, 3) + " " + s.substr(6);
    return s;
}

ZOOMSDK::ZoomSDKResolution sdk_res(int r)
{
    if (r == 1080) return ZOOMSDK::ZoomSDKResolution_1080P;
    if (r == 360) return ZOOMSDK::ZoomSDKResolution_360P;
    return ZOOMSDK::ZoomSDKResolution_720P;
}
} // namespace

ZoomBot::ZoomBot(const Config &cfg, NdiSender &ndi, NdiSender *chat_ndi)
    : m_cfg(cfg), m_ndi(ndi),
      m_director(SpeakerDirector::Settings{cfg.switch_delay_ms, cfg.min_hold_ms, cfg.silence_db,
                                           cfg.idle_mode == IdleMode::Hold ? 0 : cfg.idle_after_ms}),
      m_chat(cfg, ndi, chat_ndi)
{
}

ZoomBot::~ZoomBot() = default;

bool ZoomBot::start(const std::string &meeting_id, const std::string &passcode, std::string &error)
{
    try {
        m_meeting_number = std::stoull(meeting_id);
    } catch (...) {
        error = "Bad meeting ID.";
        return false;
    }
    m_w_name = to_w(m_cfg.bot_name);
    m_w_pass = to_w(passcode);
    m_w_zak = to_w(m_cfg.zak);
    m_w_obf = to_w(m_cfg.obf_token);

    ZOOMSDK::InitParam init;
    init.strWebDomain = L"https://zoom.us";
    init.enableLogByDefault = true;
    init.enableGenerateDump = true;
    init.rawdataOpts.videoRawdataMemoryMode = ZOOMSDK::ZoomSDKRawDataMemoryModeHeap;
    init.rawdataOpts.audioRawdataMemoryMode = ZOOMSDK::ZoomSDKRawDataMemoryModeHeap;
    init.rawdataOpts.shareRawdataMemoryMode = ZOOMSDK::ZoomSDKRawDataMemoryModeHeap;
    ZOOMSDK::SDKError err = ZOOMSDK::InitSDK(init);
    if (err != ZOOMSDK::SDKERR_SUCCESS) {
        error = "Zoom SDK failed to start (code " + std::to_string(err) +
                "). Are the SDK DLLs next to the exe?";
        return false;
    }

    err = ZOOMSDK::CreateAuthService(&m_auth);
    if (err != ZOOMSDK::SDKERR_SUCCESS || !m_auth) {
        error = "Zoom auth service failed (code " + std::to_string(err) + ").";
        return false;
    }
    m_auth->SetEvent(this);
    if (m_signin) {   // the JWT and on-behalf token come from the sign-in service
        logx::info("Getting your Zoom sign-in from " + m_signin->service() + "...");
        logx::status("meeting", "signing_in", "Signing in to Zoom...");
        fetch_later(FetchFor::Auth, 0);
        return true;
    }
    if (!authenticate(error)) return false;
    logx::info("Signing in to Zoom...");
    logx::status("meeting", "signing_in", "Signing in to Zoom...");
    return true;
}

bool ZoomBot::authenticate(std::string &error)
{
    if (!m_signin) {   // with the sign-in service, m_w_jwt is already the service's JWT
        const std::string token = jwt::make_sdk_jwt(m_cfg.client_id, m_cfg.client_secret,
                                                    static_cast<int64_t>(std::time(nullptr)) - 30);
        if (token.empty()) {
            error = "ZOOM_SDK_CLIENT_ID has unexpected characters.";
            return false;
        }
        m_w_jwt = to_w(token);
    }
    ZOOMSDK::AuthContext ctx;
    ctx.jwt_token = m_w_jwt.c_str();
    const ZOOMSDK::SDKError err = m_auth->SDKAuth(ctx);
    if (err != ZOOMSDK::SDKERR_SUCCESS) {
        error = "Zoom SDKAuth call failed (code " + std::to_string(err) + ").";
        return false;
    }
    return true;
}

void ZoomBot::onAuthenticationReturn(ZOOMSDK::AuthResult ret)
{
    if (ret != ZOOMSDK::AUTHRET_SUCCESS) {
        logx::error(std::string("Zoom sign-in failed: ") + auth_name(ret) + " (code " +
                    std::to_string(ret) + ")");
        if (!m_joined_once) logx::status("meeting", "failed", std::string("Zoom sign-in failed: ") + auth_name(ret));
        if (!m_joined_once) finish(2);
        return;
    }
    if (m_joined_once) {
        logx::info("Zoom sign-in renewed.");
        return;
    }
    logx::info("Zoom sign-in OK.");
    m_joined_once = true;
    apply_settings();
    join();
}

void ZoomBot::apply_settings()
{
    if (ZOOMSDK::CreateSettingService(&m_settings) != ZOOMSDK::SDKERR_SUCCESS || !m_settings) {
        logx::warn("Could not open Zoom settings; continuing with defaults.");
        return;
    }
    if (auto *a = m_settings->GetAudioSettings()) {
        a->EnableAutoJoinAudio(true);              // needed to receive meeting audio
        a->EnableAlwaysMuteMicWhenJoinVoip(true);  // never send this PC's mic into the meeting
    }
    if (auto *v = m_settings->GetVideoSettings()) {
        v->EnableAutoTurnOffVideoWhenJoinMeeting(true);
        v->EnableHDVideo(true);
        v->EnableVideoPreviewDialog(false);        // otherwise a "Join" preview window blocks the bot
    }
}

void ZoomBot::join()
{
    if (!m_meeting) {   // (joining again after "authorized user not in meeting" reuses it)
        if (ZOOMSDK::CreateMeetingService(&m_meeting) != ZOOMSDK::SDKERR_SUCCESS || !m_meeting) {
            logx::error("Zoom meeting service failed to start.");
            finish(2);
            return;
        }
        m_meeting->SetEvent(this);
    }

    ZOOMSDK::JoinParam jp;  // zero-initialised by its constructor
    jp.userType = ZOOMSDK::SDK_UT_WITHOUT_LOGIN;
    ZOOMSDK::JoinParam4WithoutLogin &p = jp.param.withoutloginuserJoin;
    p.meetingNumber = m_meeting_number;
    p.userName = m_w_name.c_str();
    p.psw = m_w_pass.empty() ? nullptr : m_w_pass.c_str();
    p.userZAK = m_w_zak.empty() ? nullptr : m_w_zak.c_str();
    p.onBehalfToken = m_w_obf.empty() ? nullptr : m_w_obf.c_str();
    p.isVideoOff = true;
    p.isAudioOff = false;
    p.isMyVoiceInMix = false;
    p.isAudioRawDataStereo = true;
    p.eAudioRawdataSamplingRate = ZOOMSDK::AudioRawdataSamplingRate_48K;
    // NDI assumes BT.709 for HD and BT.601 for SD sizes.
    p.eVideoRawdataColorspace = m_cfg.resolution >= 720 ? ZOOMSDK::VideoRawdataColorspace_BT709_L
                                                        : ZOOMSDK::VideoRawdataColorspace_BT601_L;
    const ZOOMSDK::SDKError err = m_meeting->Join(jp);
    if (err != ZOOMSDK::SDKERR_SUCCESS) {
        logx::error("Join call failed (code " + std::to_string(err) + ").");
        logx::status("meeting", "failed", "Could not join (code " + std::to_string(err) + ")");
        finish(2);
        return;
    }
    logx::info("Joining meeting " + std::to_string(m_meeting_number) + " as \"" + m_cfg.bot_name + "\"...");
    logx::status("meeting", "joining", "Joining meeting " + pretty_id(m_meeting_number) + "...");
}

void ZoomBot::onMeetingStatusChanged(ZOOMSDK::MeetingStatus status, int result)
{
    switch (status) {
    case ZOOMSDK::MEETING_STATUS_CONNECTING:
        logx::info("Connecting...");
        logx::status("meeting", "connecting", "Connecting to meeting " + pretty_id(m_meeting_number) + "...");
        break;
    case ZOOMSDK::MEETING_STATUS_WAITINGFORHOST:
        logx::info("Waiting for the host to start the meeting...");
        logx::status("meeting", "waiting_host", "Waiting for the host to start the meeting");
        break;
    case ZOOMSDK::MEETING_STATUS_IN_WAITING_ROOM:
        logx::info("In the waiting room. Admit \"" + m_cfg.bot_name + "\" from the host's Participants list.");
        logx::status("meeting", "waiting_room", "In the waiting room: the host must admit \"" + m_cfg.bot_name + "\"");
        break;
    case ZOOMSDK::MEETING_STATUS_INMEETING:
        logx::info("In the meeting.");
        logx::status("meeting", "in_meeting", "In meeting " + pretty_id(m_meeting_number));
        m_obf_retries = 0;
        m_wait_since_ms = 0;
        stop_raw();                  // permission must be re-checked after breakouts / reconnects
        m_in_meeting = true;
        m_privilege_requested = false;
        m_permission_declined = false;
        m_my_id = 0;
        m_next_raw_try_ms = 0;
        m_next_request_ms = 0;
        m_chat_ctrl = nullptr;       // tick() hooks the chat again (breakout rooms have their own)
        break;
    case ZOOMSDK::MEETING_STATUS_JOIN_BREAKOUT_ROOM:
    case ZOOMSDK::MEETING_STATUS_LEAVE_BREAKOUT_ROOM:
    case ZOOMSDK::MEETING_STATUS_DISCONNECTING:
        if (status != ZOOMSDK::MEETING_STATUS_DISCONNECTING)
            logx::status("meeting", "connecting", "Moving between breakout rooms...");
        m_in_meeting = false;
        stop_raw();
        break;
    case ZOOMSDK::MEETING_STATUS_RECONNECTING:
        logx::warn("Connection lost, reconnecting...");
        logx::status("meeting", "reconnecting", "Connection lost, reconnecting...");
        m_in_meeting = false;
        stop_raw();
        break;
    case ZOOMSDK::MEETING_STATUS_FAILED:
        // Signed in with Zoom: the on-behalf token only works once the signed-in user is in
        // the meeting. Zoom asks apps to retry every few seconds; each try needs a new token.
        if (m_signin && !m_leaving &&
            (result == ZOOMSDK::MEETING_FAIL_AUTHORIZED_USER_NOT_INMEETING ||
             ((result == ZOOMSDK::MEETING_FAIL_ON_BEHALF_TOKEN_INVALID ||
               result == ZOOMSDK::MEETING_FAIL_APP_PRIVILEGE_TOKEN_ERROR) && m_obf_retries++ < 3))) {
            if (result == ZOOMSDK::MEETING_FAIL_AUTHORIZED_USER_NOT_INMEETING) {
                if (m_signin_note != "not in meeting") {
                    m_signin_note = "not in meeting";
                    logx::info("Waiting for you to join meeting " + pretty_id(m_meeting_number) +
                               " in Zoom (the Zoom user you signed in with). Trying again every few seconds.");
                }
                logx::status("meeting", "waiting_user", "Waiting for you to join the meeting in Zoom");
            } else {
                logx::warn("Zoom didn't accept the join token (code " + std::to_string(result) + "). Trying a new one.");
            }
            m_in_meeting = false;
            stop_raw();
            wait_for_user(FetchFor::Join, tick_ms());
            break;
        }
        logx::error("Could not join: " + fail_hint(result) + " (code " + std::to_string(result) + ")");
        logx::status("meeting", "failed", "Could not join: " + fail_hint(result) + " (code " + std::to_string(result) + ")");
        m_in_meeting = false;
        stop_raw();
        finish(3);
        break;
    case ZOOMSDK::MEETING_STATUS_ENDED:
        logx::info("Meeting ended / left (reason " + std::to_string(result) + ").");
        logx::status("meeting", "ended", m_leaving ? "Left the meeting" : "The meeting ended");
        m_in_meeting = false;
        stop_raw();
        finish(0);
        break;
    default:
        break;
    }
}

// ---- Recording permission ----------------------------------------------------

void ZoomBot::onRecordPrivilegeChanged(bool can_record)
{
    if (can_record) m_privilege_retry = true;   // try right away
    else m_privilege_lost = true;
}

void ZoomBot::onLocalRecordingPrivilegeRequestStatus(ZOOMSDK::RequestLocalRecordingStatus status)
{
    if (status == ZOOMSDK::RequestLocalRecording_Granted) {
        logx::info("Host allowed recording.");
        m_privilege_retry = true;
    } else {
        // Ask only once: no repeat requests after a "no" or no answer. The host can still
        // allow recording later (Participants list, or make the bot a co-host).
        logx::warn(std::string(status == ZOOMSDK::RequestLocalRecording_Denied
                                   ? "Host denied recording permission."
                                   : "The host didn't answer the recording request.") +
                   " Not asking again: the host can allow recording for \"" + m_cfg.bot_name +
                   "\" from the Participants list, or make it a co-host.");
        m_permission_declined = true;
    }
}

void ZoomBot::try_start_raw(int64_t now_ms)
{
    if (m_privilege_retry.exchange(false)) m_next_raw_try_ms = 0;
    if (now_ms < m_next_raw_try_ms) return;
    m_next_raw_try_ms = now_ms + 1000;

    if (!m_rec) {
        m_rec = m_meeting->GetMeetingRecordingController();
        if (!m_rec) return;
        m_rec->SetEvent(this);
    }

    if (m_rec->CanStartRawRecording() == ZOOMSDK::SDKERR_SUCCESS) {
        const ZOOMSDK::SDKError err = m_rec->StartRawRecording();
        if (err != ZOOMSDK::SDKERR_SUCCESS) {
            logx::warn("StartRawRecording failed (code " + std::to_string(err) + "), retrying.");
            return;
        }
        m_renderer_gone = false;
        if (ZOOMSDK::createRenderer(&m_renderer, this) != ZOOMSDK::SDKERR_SUCCESS || !m_renderer) {
            logx::error("Could not create the video renderer; retrying.");
            m_renderer = nullptr;
            m_rec->StopRawRecording();
            m_next_raw_try_ms = now_ms + 5000;
            return;
        }
        m_renderer->setRawDataResolution(sdk_res(m_cfg.resolution));
        m_raw_started = true;
        m_audio_subscribed = false;
        m_next_audio_try_ms = 0;
        m_director.reset();
        m_showing = 0;
        logx::info("Recording permission OK. Following the active speaker.");
        logx::status("meeting", "live", "In meeting " + pretty_id(m_meeting_number));
        ensure_audio(now_ms);
        return;
    }

    logx::status("meeting", "waiting_permission",
                 "In meeting " + pretty_id(m_meeting_number) +
                     (m_permission_declined ? ": the host didn't allow recording"
                                            : ": waiting for the host to allow recording"));
    if (!m_privilege_requested && now_ms >= m_next_request_ms) {
        const ZOOMSDK::SDKError err = m_rec->RequestLocalRecordingPrivilege();
        if (err == ZOOMSDK::SDKERR_SUCCESS) {
            m_privilege_requested = true;
            m_request_fail_logged = false;
            logx::info("Asked the host for recording permission.");
        } else {
            // Fails while no host is in the meeting yet: keep asking until one can answer.
            m_next_request_ms = now_ms + 5000;
            if (!m_request_fail_logged) {
                m_request_fail_logged = true;
                logx::info("Could not ask for recording permission yet (code " + std::to_string(err) +
                           "); retrying every 5 s.");
            }
        }
    }
    if (now_ms >= m_next_wait_log_ms) {
        m_next_wait_log_ms = now_ms + (m_permission_declined ? 120000 : 30000);
        logx::warn(m_permission_declined
                       ? "No recording permission. Waiting for the host to allow \"" + m_cfg.bot_name +
                             "\" from the Participants list, or make it a co-host."
                       : "Waiting for recording permission: the host must click Allow, or make \"" +
                             m_cfg.bot_name + "\" a co-host.");
    }
}

void ZoomBot::ensure_audio(int64_t now_ms)
{
    if (m_audio_subscribed || now_ms < m_next_audio_try_ms) return;
    m_next_audio_try_ms = now_ms + 1000;
    auto *audio = ZOOMSDK::GetAudioRawdataHelper();
    if (!audio) return;
    const ZOOMSDK::SDKError err = audio->subscribe(this);
    if (err == ZOOMSDK::SDKERR_SUCCESS) {
        m_audio_subscribed = true;
        logx::info("Listening to meeting audio.");
        return;
    }
    if (err == ZOOMSDK::SDKERR_NOT_JOIN_AUDIO && m_meeting) {
        // Not in computer audio yet (e.g. no speakers on this PC): join it ourselves.
        if (auto *ac = m_meeting->GetMeetingAudioController()) ac->JoinVoip();
    }
    if (now_ms >= m_next_wait_log_ms) {
        m_next_wait_log_ms = now_ms + 30000;
        logx::warn("Audio not available yet (code " + std::to_string(err) + "), retrying.");
    }
}

void ZoomBot::stop_raw()
{
    if (m_renderer) {
        ZOOMSDK::IZoomSDKRenderer *r = m_renderer;
        m_renderer = nullptr;
        r->unSubscribe();
        ZOOMSDK::destroyRenderer(r);
    }
    if (m_audio_subscribed) {
        if (auto *audio = ZOOMSDK::GetAudioRawdataHelper()) audio->unSubscribe();
        m_audio_subscribed = false;
    }
    if (m_raw_started && m_rec) m_rec->StopRawRecording();
    if (m_rec) {
        m_rec->SetEvent(nullptr);
        m_rec = nullptr;      // re-fetched after (re)joining
    }
    m_raw_started = false;
    m_renderer_gone = false;
    m_showing = 0;
    m_subscribed = false;
    set_video_blocked(false);
    m_card_shown = 0;
    m_cards.clear();              // user IDs can change after a reconnect / breakout
    m_avatar_requested.clear();
    m_levels.clear();
    m_director.reset();
}

// ---- Speaker following ------------------------------------------------------

ZOOMSDK::IUserInfo *ZoomBot::user(uint32_t id)
{
    if (id == 0 || !m_meeting) return nullptr;
    auto *parts = m_meeting->GetMeetingParticipantsController();
    return parts ? parts->GetUserByUserID(id) : nullptr;
}

bool ZoomBot::camera_on(uint32_t id)
{
    ZOOMSDK::IUserInfo *u = user(id);
    return u && u->IsVideoOn();
}

bool ZoomBot::eligible(uint32_t id)
{
    if (id == 0 || id == m_my_id) return false;
    ZOOMSDK::IUserInfo *u = user(id);
    if (!u) return false;
    return m_cfg.no_camera == NoCamera::Picture || u->IsVideoOn();
}

std::string ZoomBot::user_name(uint32_t id)
{
    ZOOMSDK::IUserInfo *u = user(id);
    std::string n = u ? to_utf8(u->GetUserName()) : std::string();
    return n.empty() ? std::string("user ") + std::to_string(id) : n;
}

void ZoomBot::set_video_blocked(bool blocked)
{
    if (blocked == m_video_blocked) return;
    m_video_blocked = blocked;
    m_ndi.block_i420(blocked);
}

void ZoomBot::switch_to(uint32_t id, int64_t now_ms)
{
    if (!m_renderer || m_renderer_gone || id == m_showing) return;
    m_self_unsub = true;             // our own unSubscribe fires RawData_Off; don't log it
    m_renderer->unSubscribe();
    m_self_unsub = false;
    m_subscribed = false;
    if (m_renderer_gone || !m_renderer) return;    // destroyed during unSubscribe; tick recovers
    m_showing = id;
    m_shown_since_ms = now_ms;
    m_next_sub_try_ms = 0;
    m_resub_wait_ms = 3000;
    m_sub_fail_logged = false;
    m_no_video_logged = false;
    if (id == 0) return;
    m_idle_logged = false;
    const bool cam = camera_on(id);
    logx::info("Now showing: " + user_name(id) + (cam ? "" : " (camera off: profile picture)"));
    // Camera-off speakers get their card; their video is subscribed once the camera comes on.
    if (cam) keep_video_subscribed(now_ms);
}

// Subscribe to the shown speaker's video when their camera is on (retry each
// second on failure), and re-subscribe if their video stops arriving.
void ZoomBot::keep_video_subscribed(int64_t now_ms)
{
    if (!m_renderer || m_renderer_gone || m_showing == 0 || now_ms < m_next_sub_try_ms || !camera_on(m_showing))
        return;
    if (m_subscribed) {
        const int64_t last = m_last_frame_ms.load();
        if (last > m_subscribed_ms) m_resub_wait_ms = 3000;   // video is flowing
        if (now_ms - std::max(last, m_subscribed_ms) < m_resub_wait_ms) return;
        // Camera on but no video: subscribe again, waiting longer each time (3, 6, 12 ... 30 s).
        if (!m_no_video_logged) {
            m_no_video_logged = true;
            logx::warn("No video from " + user_name(m_showing) + " although their camera is on; retrying.");
        }
        m_resub_wait_ms = std::min<int64_t>(m_resub_wait_ms * 2, 30000);
        m_self_unsub = true;
        m_renderer->unSubscribe();
        m_self_unsub = false;
        m_subscribed = false;
        if (m_renderer_gone || !m_renderer) return;
    }
    if (m_renderer_gone) return;
    const ZOOMSDK::SDKError err = m_renderer->subscribe(m_showing, ZOOMSDK::RAW_DATA_TYPE_VIDEO);
    if (err != ZOOMSDK::SDKERR_SUCCESS) {
        m_next_sub_try_ms = now_ms + 1000;
        if (!m_sub_fail_logged) {
            m_sub_fail_logged = true;
            logx::warn("Could not show " + user_name(m_showing) + "'s video (code " + std::to_string(err) +
                       "); retrying.");
        }
        return;
    }
    m_subscribed = true;
    m_sub_fail_logged = false;
    m_subscribed_ms = now_ms;
    m_next_sub_try_ms = now_ms + 1000;
}

// The camera-off card for a user, rebuilt when their name or picture changes.
const BgraImage &ZoomBot::card_for(uint32_t id, int64_t now_ms)
{
    if (m_cards.size() >= 8 && !m_cards.count(id)) {   // ~8 MB each at 1080p: drop one
        auto victim = m_cards.begin();
        if (victim->first == m_card_shown) ++victim;
        if (victim != m_cards.end()) m_cards.erase(victim);
    }
    Card &c = m_cards[id];
    ZOOMSDK::IUserInfo *u = user(id);
    auto *parts = m_meeting ? m_meeting->GetMeetingParticipantsController() : nullptr;
    const std::string name = user_name(id);
    std::string path;
    if (u && !(parts && parts->IsParticipantProfilePicturesHidden())) {
        path = to_utf8(u->GetAvatarPath());
        if (path.empty() && parts && m_avatar_requested.insert(id).second) {
            // Zoom downloads pictures on demand; GetAvatarPath() fills in once it has it.
            const ZOOMSDK::SDKError err = parts->RequestAvatarForUser(id);
            if (err != ZOOMSDK::SDKERR_SUCCESS)
                logx::info("Zoom has no profile picture for " + name + " (code " + std::to_string(err) + ").");
        }
    }
    const bool retry = !path.empty() && !c.avatar_ok && c.tries < 5 && now_ms >= c.retry_ms;
    if (!c.frame.empty() && name == c.name && path == c.avatar_path && !retry) return c.frame;
    if (path != c.avatar_path) c.tries = 0;

    int ow = 0, oh = 0;
    output_size(m_cfg.resolution, ow, oh);
    const CardLayout L = card_layout(ow, oh);
    CardParts cp;
    c.avatar_ok = false;
    if (!path.empty()) {
        std::string err;
        if (load_image(path, cp.avatar, err)) {
            c.avatar_ok = true;
            logx::info("Profile picture for " + name + ": " + std::to_string(cp.avatar.width) + "x" +
                       std::to_string(cp.avatar.height) + ".");
        } else {
            if (c.tries == 0) logx::warn(err + "; showing initials for " + name + ".");
            ++c.tries;
            c.retry_ms = now_ms + 2000;   // the download may still be finishing
        }
    } else if (c.frame.empty()) {
        logx::info("No profile picture for " + name + " yet; showing initials.");
    }
    accent_for(name, cp.accent);
    bool text_ok = render_text(name, L.name_px, L.name_max_w, false, cp.name);
    if (!c.avatar_ok) {
        const std::string ini = (u && u->IsPurePhoneUser()) ? std::string(kPhoneGlyph) : name_initials(name);
        text_ok = render_text(ini, L.initials_px, L.radius * 2, true, cp.initials, ini == kPhoneGlyph) && text_ok;
    }
    if (!text_ok && !m_text_fail_logged) {
        m_text_fail_logged = true;
        logx::warn("Could not draw the name text on the camera-off card.");
    }
    c.frame = make_speaker_card(ow, oh, cp);
    c.name = name;
    c.avatar_path = path;
    return c.frame;
}

void ZoomBot::tick(int64_t now_ms)
{
    if (m_reauth.exchange(false) && m_auth) {
        logx::info("Renewing Zoom sign-in...");
        std::string err;
        if (m_signin) fetch_later(FetchFor::Renew, 0);   // a new JWT from the sign-in service
        else if (!authenticate(err)) logx::warn(err);
    }
    signin_tick(now_ms);
    if (m_in_meeting && m_meeting) follow_speaker(now_ms);
    send_fill_frame(now_ms);
    if (m_chat.enabled()) {
        if (m_in_meeting && m_meeting && !m_chat_ctrl) hook_chat();
        chat_tick(now_ms);
    }
}

// ---- Chat pop-ups -----------------------------------------------------------------

bool ZoomBot::read_chat(ZOOMSDK::IChatMsgInfo *msg, ChatEvent &e)
{
    if (!msg) return false;
    if (msg->IsChatToWaitingroom() || msg->GetChatMessageType() == ZOOMSDK::SDKChatMessageType_To_WaitingRoomUsers)
        return false;   // host talking to people in the waiting room
    e.id = to_utf8(msg->GetMessageID());
    e.sender = to_utf8(msg->GetSenderDisplayName());
    e.text = to_utf8(msg->GetContent());
    e.sender_id = msg->GetSenderUserId();
    // Only "to everyone" is public; webinar panelist-only chat counts as private.
    e.to_private = !msg->IsChatToAll() && msg->GetChatMessageType() != ZOOMSDK::SDKChatMessageType_To_All;
    e.sent = static_cast<int64_t>(msg->GetTimeStamp());
    return true;
}

void ZoomBot::queue_chat(ChatEvent e)
{
    std::lock_guard<std::mutex> lk(m_chat_mtx);
    if (m_chat_in.size() < 200) m_chat_in.push_back(std::move(e));
}

void ZoomBot::onChatMsgNotification(ZOOMSDK::IChatMsgInfo *msg, const zchar_t *)
{
    ChatEvent e;
    if (!read_chat(msg, e)) return;
    e.kind = ChatEvent::New;
    queue_chat(std::move(e));
}

void ZoomBot::onChatMessageEditNotification(ZOOMSDK::IChatMsgInfo *msg)
{
    ChatEvent e;
    if (!read_chat(msg, e)) return;
    e.kind = ChatEvent::Edit;
    queue_chat(std::move(e));
}

void ZoomBot::onChatMsgDeleteNotification(const zchar_t *msg_id, ZOOMSDK::SDKChatMessageDeleteType)
{
    ChatEvent e;
    e.kind = ChatEvent::Delete;
    e.id = to_utf8(msg_id);
    if (!e.id.empty()) queue_chat(std::move(e));
}

void ZoomBot::onChatStatusChangedNotification(ZOOMSDK::ChatStatus *status)
{
    if (status) m_chat_off = status->is_chat_off ? 1 : 0;
}

void ZoomBot::hook_chat()
{
    m_chat_ctrl = m_meeting->GetMeetingChatController();
    if (!m_chat_ctrl) return;   // try again next tick
    m_chat_ctrl->SetEvent(this);
    m_chat_hooked_ms = tick_ms();
    if (!m_chat_announced) {
        m_chat_announced = true;
        logx::info(std::string("Showing Zoom chat messages (") +
                   (m_cfg.chat_mode == ChatMode::Source ? "NDI source \"" + m_cfg.chat_ndi_name + "\"" : "on the speaker video") +
                   ").");
    }
    if (const ZOOMSDK::ChatStatus *st = m_chat_ctrl->GetChatStatus()) m_chat_off = st->is_chat_off ? 1 : 0;
}

// Picture file for a participant ("" if none / hidden). request = ask Zoom to download it.
std::string ZoomBot::avatar_path(uint32_t id, bool request)
{
    ZOOMSDK::IUserInfo *u = user(id);
    auto *parts = m_meeting ? m_meeting->GetMeetingParticipantsController() : nullptr;
    if (!u || (parts && parts->IsParticipantProfilePicturesHidden())) return {};
    std::string path = to_utf8(u->GetAvatarPath());
    if (path.empty() && request && parts && m_avatar_requested.insert(id).second) parts->RequestAvatarForUser(id);
    return path;
}

BgraImage ZoomBot::chat_avatar(uint32_t id)
{
    const std::string path = avatar_path(id, false);
    if (path.empty()) return {};
    auto it = m_chat_avatars.find(path);
    if (it != m_chat_avatars.end()) return it->second;
    if (m_chat_avatars.size() >= 32) m_chat_avatars.clear();
    BgraImage img;
    std::string err;
    if (!load_image(path, img, err)) return {};   // maybe still downloading; next message tries again
    m_chat_avatars[path] = img;
    return img;
}

void ZoomBot::chat_tick(int64_t now_ms)
{
    const int off = m_chat_off.exchange(-1);
    if (off == 1 && !m_chat_was_off) logx::warn("Chat is turned off in this meeting; no messages will show.");
    else if (off == 0 && m_chat_was_off) logx::info("Meeting chat was turned back on.");
    if (off != -1) m_chat_was_off = off == 1;

    std::vector<ChatEvent> in;
    {
        std::lock_guard<std::mutex> lk(m_chat_mtx);
        in.swap(m_chat_in);
    }
    for (ChatEvent &e : in) {
        if (e.kind == ChatEvent::Delete) {
            m_chat_wait.erase(std::remove_if(m_chat_wait.begin(), m_chat_wait.end(),
                                             [&](const ChatEvent &w) { return w.id == e.id; }),
                              m_chat_wait.end());
            if (m_chat.remove(e.id, now_ms)) logx::info("Chat message deleted; taking it off the screen.");
            continue;
        }
        if (m_my_id != 0 && e.sender_id == m_my_id) continue;
        if (e.sender.empty()) e.sender = user_name(e.sender_id);
        ZOOMSDK::IUserInfo *u = user(e.sender_id);
        const bool phone = u && u->IsPurePhoneUser();
        if (e.kind == ChatEvent::Edit) {
            bool waiting = false;
            for (ChatEvent &w : m_chat_wait)
                if (w.id == e.id) { w.text = e.text; waiting = true; }
            if (waiting || m_chat.edit(e.id, e.sender, e.text, chat_avatar(e.sender_id), phone))
                logx::info("Chat message edited by " + e.sender + ": " + chat_log_text(e.text));
            continue;
        }
        const int64_t age = e.sent > 0 ? static_cast<int64_t>(std::time(nullptr)) - e.sent : 0;
        if (!m_chat_clock_logged) {
            m_chat_clock_logged = true;
            logx::info("First chat message timestamp: " + std::to_string(e.sent) + " (" + std::to_string(age) +
                       " s before this PC's clock).");
        }
        // Chat from before the bot joined, replayed right after joining: don't put it on air.
        if (age > 120 && now_ms - m_chat_hooked_ms < 15000) {
            if (m_chat_old_skipped++ == 0) logx::info("Skipping chat sent before the bot joined.");
            continue;
        }
        if (e.to_private && !m_cfg.chat_private) {
            logx::info("Private chat from " + e.sender + " (not shown, CHAT_PRIVATE=false).");
            continue;
        }
        logx::info(std::string("Chat") + (e.to_private ? " (private)" : "") + " from " + e.sender + ": " +
                   chat_log_text(e.text));
        if (e.text.empty()) continue;
        e.at_ms = now_ms;
        // No picture yet: ask Zoom for it once, and give it up to 1 s (only once per person).
        if (avatar_path(e.sender_id, true).empty() && user(e.sender_id) && !m_chat_pic_asked.count(e.sender_id))
            m_chat_pic_asked[e.sender_id] = now_ms;
        m_chat_wait.push_back(std::move(e));
    }
    // In arrival order: show each message once its sender's picture is there,
    // or after 1 s without one.
    while (!m_chat_wait.empty()) {
        ChatEvent &e = m_chat_wait.front();
        BgraImage pic = chat_avatar(e.sender_id);
        auto asked = m_chat_pic_asked.find(e.sender_id);
        const bool expect_pic = asked != m_chat_pic_asked.end() && now_ms - asked->second < 1000;
        if (pic.empty() && expect_pic && now_ms - e.at_ms < 1000) break;
        ZOOMSDK::IUserInfo *u = user(e.sender_id);
        m_chat.add(e.id, e.sender, e.text, pic, u && u->IsPurePhoneUser(), now_ms);
        m_chat_wait.pop_front();
    }
    m_chat.tick(now_ms);
}

void ZoomBot::follow_speaker(int64_t now_ms)
{
    if (m_my_id == 0)
        if (auto *parts = m_meeting->GetMeetingParticipantsController())
            if (auto *me = parts->GetMySelfUser()) m_my_id = me->GetUserID();

    if (m_privilege_lost.exchange(false) && m_raw_started) {
        logx::warn("Recording permission was removed. Stopped capturing; not asking again.");
        stop_raw();
        m_privilege_requested = true;    // don't ask again after the host took it away
        m_permission_declined = true;
    }
    if (m_raw_started && (m_renderer_gone || !m_renderer)) {
        logx::warn("Zoom closed the video renderer; restarting it.");
        stop_raw();
    }

    if (!m_raw_started) {
        try_start_raw(now_ms);
    } else {
        ensure_audio(now_ms);
        const auto levels = m_levels.snapshot(now_ms);
        const uint32_t pick = m_director.update(levels, [this](uint32_t id) { return eligible(id); }, now_ms);
        switch_to(pick, now_ms);
        keep_video_subscribed(now_ms);
    }

}

// Whenever no speaker video is going out: the speaker's camera-off card
// (NO_CAMERA=picture), or else the idle frame (image / transparent / black).
// In "hold" mode the idle frame is only sent at the start (black), then the
// last picture stays.
void ZoomBot::send_fill_frame(int64_t now_ms)
{
    const int64_t last = m_last_frame_ms.load();
    const bool picture = m_cfg.no_camera == NoCamera::Picture && m_in_meeting && m_showing != 0;
    const bool cam_off = picture && !camera_on(m_showing);
    set_video_blocked(cam_off);  // stray frames after the camera goes off would flicker
    // Camera on but no video yet / any more: wait 2 s after the cut (the previous
    // picture stays meanwhile), then show their card until video arrives.
    const bool stalled = now_ms - std::max(last, m_shown_since_ms) > 2000;
    if (picture && (cam_off || stalled)) {
        if (m_card_shown != m_showing) {
            m_card_shown = m_showing;
            m_last_black_ms = 0;     // send the new card now
        }
        if (now_ms - m_last_black_ms < 500) return;
        speaker_status("card", m_showing);
        const BgraImage &card = card_for(m_showing, now_ms);
        m_last_black_ms = now_ms;
        m_sent_card = true;
        m_ndi.send_bgra(card.width, card.height, card.pixels.data(), card.width * 4);
        return;
    }
    m_card_shown = 0;

    const bool no_video = m_showing == 0 || now_ms - last > 1000;
    if (!no_video) speaker_status("video", m_showing);
    if (!no_video || m_idle.empty()) return;
    if (m_cfg.idle_mode == IdleMode::Hold && (last != 0 || m_sent_card)) {
        speaker_status("hold", 0);
        return;
    }
    speaker_status("idle", 0);
    if (now_ms - m_last_black_ms < 500) return;
    if (!m_idle_logged) {
        m_idle_logged = true;
        logx::info("Nobody talking: showing the idle frame.");
    }
    m_last_black_ms = now_ms;
    m_ndi.send_bgra(m_idle.width, m_idle.height, m_idle.pixels.data(), m_idle.width * 4);
}

// For the settings window: what the feed shows now (only looked up when it changes).
void ZoomBot::speaker_status(const char *kind, uint32_t id)
{
    if (m_status_kind == kind && m_status_id == id) return;
    m_status_kind = kind;
    m_status_id = id;
    std::string text;
    // video / card: the name (the code says camera on or off); hold / idle: what the feed shows.
    if (m_status_kind == "video" || m_status_kind == "card") text = user_name(id);
    else if (m_status_kind == "hold") text = "Keeping the last picture";
    else
        text = m_cfg.idle_mode == IdleMode::Image         ? "Showing the idle picture"
               : m_cfg.idle_mode == IdleMode::Transparent ? "Showing nothing (transparent)"
                                                          : "Showing black";
    logx::status("speaker", m_status_kind, text);
}

// ---- Raw data callbacks (may run on SDK threads) ----------------------------

void ZoomBot::onRawDataFrameReceived(YUVRawDataI420 *data)
{
    if (!data) return;
    const int w = static_cast<int>(data->GetStreamWidth());
    const int h = static_cast<int>(data->GetStreamHeight());
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || (w & 1) || (h & 1)) return;
    // We ask for limited (video) range; Zoom occasionally sends full range anyway.
    const bool full = !data->IsLimitedI420();
    if (full && !m_frame_full_range.exchange(true)) logx::info("Zoom sent full-range video; converting.");
    m_ndi.send_i420(w, h, reinterpret_cast<const uint8_t *>(data->GetYBuffer()), w,
                    reinterpret_cast<const uint8_t *>(data->GetUBuffer()), w / 2,
                    reinterpret_cast<const uint8_t *>(data->GetVBuffer()), w / 2, full);
    m_last_frame_ms.store(tick_ms());
}

void ZoomBot::onRawDataStatusChanged(RawDataStatus status)
{
    if (status == RawData_Off && !m_self_unsub) logx::info("Speaker video paused by Zoom.");
}

void ZoomBot::onRendererBeDestroyed() { m_renderer_gone = true; }

void ZoomBot::onMixedAudioRawDataReceived(AudioRawData *data)
{
    if (!m_cfg.send_audio || !data || data->GetBufferLen() == 0) return;
    const int ch = static_cast<int>(data->GetChannelNum());
    if (ch <= 0) return;
    const int frames = static_cast<int>(data->GetBufferLen() / (2u * static_cast<unsigned>(ch)));
    m_ndi.send_audio_s16(reinterpret_cast<const int16_t *>(data->GetBuffer()), frames, ch,
                         static_cast<int>(data->GetSampleRate()));
}

void ZoomBot::onOneWayAudioRawDataReceived(AudioRawData *data, uint32_t user_id)
{
    if (!data || data->GetBufferLen() == 0) return;
    const int ch = static_cast<int>(data->GetChannelNum());
    if (ch <= 0) return;
    const size_t frames = data->GetBufferLen() / (2u * static_cast<unsigned>(ch));
    m_levels.feed(user_id, reinterpret_cast<const int16_t *>(data->GetBuffer()), frames, ch, tick_ms());
}

// ---- Leaving -----------------------------------------------------------------

void ZoomBot::leave()
{
    if (m_finished) return;
    m_leaving = true;
    const ZOOMSDK::MeetingStatus st = m_meeting ? m_meeting->GetMeetingStatus() : ZOOMSDK::MEETING_STATUS_IDLE;
    if (m_meeting && st != ZOOMSDK::MEETING_STATUS_IDLE && st != ZOOMSDK::MEETING_STATUS_ENDED &&
        st != ZOOMSDK::MEETING_STATUS_FAILED) {
        logx::info("Leaving the meeting...");
        logx::status("meeting", "leaving", "Leaving the meeting...");
        stop_raw();
        m_meeting->Leave(ZOOMSDK::LEAVE_MEETING);
    } else {
        finish(0);
    }
}

// ---- Sign-in service -------------------------------------------------------------

void ZoomBot::fetch_later(FetchFor what, int64_t at_ms)
{
    m_fetch_for = what;
    m_fetch_at_ms = at_ms;
}

void ZoomBot::signin_tick(int64_t now_ms)
{
    if (!m_signin) return;
    if (m_fetch) {
        const std::shared_ptr<Fetch> f = m_fetch;
        {
            std::lock_guard<std::mutex> lock(f->m);
            if (!f->done) return;
        }
        m_fetch.reset();
        if (m_leaving || m_finished) return;   // Stop was pressed while it was running
        signin_answer(*f, now_ms);   // the thread is done with f
        return;
    }
    if (m_fetch_for == FetchFor::None || now_ms < m_fetch_at_ms || m_leaving || m_finished) return;
    auto f = std::make_shared<Fetch>();
    m_fetch = f;
    // Detached: a slow network must never hold up leaving; main() ends the process anyway.
    std::thread([f, client = m_signin, mn = m_meeting_number] {
        user_auth::JoinTokens t;
        std::string msg;
        const user_auth::Reply r = client->join_tokens(mn, t, msg);
        std::lock_guard<std::mutex> lock(f->m);
        f->reply = r;
        f->tokens = std::move(t);
        f->message = std::move(msg);
        f->done = true;
    }).detach();
}

void ZoomBot::wait_for_user(FetchFor what, int64_t now_ms)
{
    if (!m_wait_since_ms) m_wait_since_ms = now_ms;
    const int64_t waited = now_ms - m_wait_since_ms;
    if (waited > 30 * 60 * 1000LL) {
        const std::string msg = "Gave up after 30 minutes: you didn't join meeting " + pretty_id(m_meeting_number) +
                                " in Zoom as the user you signed in with.";
        logx::error(msg);
        logx::status("meeting", "failed", msg);
        m_fetch_for = FetchFor::None;
        finish(3);
        return;
    }
    // Zoom asks for a retry every 1-5 s; after 2 minutes, every 10 s is plenty.
    fetch_later(what, now_ms + (waited < 120000 ? 3000 : 10000));
}

void ZoomBot::signin_answer(const Fetch &f, int64_t now_ms)
{
    const FetchFor what = m_fetch_for;
    if (f.reply != user_auth::Reply::Error) {
        m_error_since_ms = 0;
        m_error_count = 0;
    }
    switch (f.reply) {
    case user_auth::Reply::Ok: {
        if (!f.message.empty()) logx::warn(f.message);   // e.g. the new sign-in couldn't be saved
        m_fetch_for = FetchFor::None;
        m_w_obf = to_w(f.tokens.obf_token);
        if (what == FetchFor::Join) {
            join();
            return;
        }
        m_w_jwt = to_w(f.tokens.jwt);
        std::string err;
        if (!authenticate(err)) {
            logx::error(err);
            if (what == FetchFor::Auth) {
                logx::status("meeting", "failed", err);
                finish(2);
            }
        } else if (what == FetchFor::Auth) {
            m_signin_note.clear();
            logx::info("Signing in to Zoom...");
        }
        return;
    }
    case user_auth::Reply::Wait:
        if (what == FetchFor::Renew) {   // in the meeting already: try again a bit later
            fetch_later(what, now_ms + 30000);
            return;
        }
        if (m_signin_note != f.message) {
            m_signin_note = f.message;
            logx::info("Waiting for you to join meeting " + pretty_id(m_meeting_number) + " in Zoom (" + f.message + ").");
        }
        logx::status("meeting", "waiting_user", "Waiting for you to join the meeting in Zoom");
        wait_for_user(what, now_ms);
        return;
    case user_auth::Reply::SignedOut:
        m_fetch_for = FetchFor::None;
        logx::error(f.message);
        if (what == FetchFor::Renew) {
            logx::warn("Staying in the meeting for now; sign in with Zoom again before the next one.");
            return;
        }
        logx::status("meeting", "failed", f.message);
        finish(2);
        return;
    case user_auth::Reply::Error: {
        if (!m_error_since_ms) m_error_since_ms = now_ms;
        const int64_t delay = std::min<int64_t>(60000, 5000LL << std::min(m_error_count++, 4));   // 5 s .. 60 s
        if (m_signin_note != f.message) {
            m_signin_note = f.message;
            logx::warn(f.message + " Trying again shortly.");
        }
        if (what != FetchFor::Renew) {
            if (now_ms - m_error_since_ms > 10 * 60 * 1000LL) {
                logx::status("meeting", "failed", "The sign-in service kept failing: " + f.message);
                m_fetch_for = FetchFor::None;
                finish(2);
                return;
            }
            logx::status("meeting", "service_retry", "Can't reach the sign-in service. Trying again...");
        }
        fetch_later(what, now_ms + delay);
        return;
    }
    }
}

void ZoomBot::finish(int code)
{
    if (m_finished) return;
    m_finished = true;
    m_exit_code = code;
}

void ZoomBot::shutdown()
{
    stop_raw();
    if (m_chat_ctrl) {
        m_chat_ctrl->SetEvent(nullptr);
        m_chat_ctrl = nullptr;
    }
    if (m_meeting) {
        m_meeting->SetEvent(nullptr);
        ZOOMSDK::DestroyMeetingService(m_meeting);
        m_meeting = nullptr;
    }
    if (m_settings) {
        ZOOMSDK::DestroySettingService(m_settings);
        m_settings = nullptr;
    }
    if (m_auth) {
        m_auth->SetEvent(nullptr);
        ZOOMSDK::DestroyAuthService(m_auth);
        m_auth = nullptr;
    }
    ZOOMSDK::CleanUPSDK();
}
