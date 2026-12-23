// Unit tests for the parts that don't need Zoom or NDI. Runs on any OS:
//   cmake --build build --target unit_tests && ctest --test-dir build
#include "../src/audio_levels.h"
#include "../src/chat_overlay.h"
#include "../src/config.h"
#include "../src/idle_frame.h"
#include "../src/jwt.h"
#include "../src/user_auth.h"
#include "../src/settings_form.h"
#include "../src/speaker_card.h"
#include "../src/speaker_director.h"
#include "../src/test_pattern.h"
#include "../src/ui_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
    } while (0)

static void test_sha_hmac_jwt()
{
    // FIPS 180-2 vectors
    CHECK(jwt::sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(jwt::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(jwt::sha256_hex(std::string(1000, 'a')).substr(0, 16) == "41edece42d63e8d9");
    // RFC 4231 test case 2
    std::string mac = jwt::hmac_sha256("Jefe", "what do ya want for nothing?");
    std::string hex;
    char b[3];
    for (unsigned char c : mac) { std::snprintf(b, sizeof b, "%02x", c); hex += b; }
    CHECK(hex == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // RFC 4231 test case 6 (key longer than block size)
    mac = jwt::hmac_sha256(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First");
    hex.clear();
    for (unsigned char c : mac) { std::snprintf(b, sizeof b, "%02x", c); hex += b; }
    CHECK(hex == "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");

    CHECK(jwt::base64url("") == "");
    CHECK(jwt::base64url("f") == "Zg");
    CHECK(jwt::base64url("fo") == "Zm8");
    CHECK(jwt::base64url("foo") == "Zm9v");
    CHECK(jwt::base64url("\xfb\xff") == "-_8");

    const std::string t = jwt::make_sdk_jwt("abcDEF123", "secret", 1700000000, 7200);
    CHECK(std::count(t.begin(), t.end(), '.') == 2);
    CHECK(t.rfind("eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.", 0) == 0);  // {"alg":"HS256","typ":"JWT"}
    const std::string body = t.substr(t.find('.') + 1, t.rfind('.') - t.find('.') - 1);
    CHECK(body == jwt::base64url(R"({"appKey":"abcDEF123","iat":1700000000,"exp":1700007200,"tokenExp":1700007200})"));
    const std::string signing = t.substr(0, t.rfind('.'));
    CHECK(t.substr(t.rfind('.') + 1) == jwt::base64url(jwt::hmac_sha256("secret", signing)));
    CHECK(jwt::make_sdk_jwt("bad\"id", "s", 0).empty());
}

static void test_config()
{
    const auto kv = parse_env(
        "# comment\r\n"
        "ZOOM_SDK_CLIENT_ID=abc123\r\n"
        "export ZOOM_SDK_CLIENT_SECRET=\"s3cr#t\"\n"
        "BOT_NAME='SimpleSpeaker Feed 2'\n"
        "RESOLUTION=1080   # full HD\n"
        "SWITCH_DELAY_MS=900\n"
        "MIN_HOLD_MS=abc\n"
        "SILENCE_DB=-50\n"
        "VIDEO_ONLY=no\n"
        "NO_VIDEO=black\n"
        "garbage line\n");
    Config c;
    const std::string problems = c.apply(kv);
    CHECK(c.client_id == "abc123");
    CHECK(c.client_secret == "s3cr#t");
    CHECK(c.bot_name == "SimpleSpeaker Feed 2");
    CHECK(c.resolution == 1080);
    CHECK(c.switch_delay_ms == 900);
    CHECK(c.min_hold_ms == 2000);                 // bad value -> default
    CHECK(problems.find("MIN_HOLD_MS") != std::string::npos);
    CHECK(std::fabs(c.silence_db + 50.0) < 1e-9);
    CHECK(c.no_camera == NoCamera::Picture);      // old VIDEO_ONLY=no
    CHECK(c.idle_mode == IdleMode::Black);        // old NO_VIDEO name still works
    CHECK(c.ndi_name == "ZOOM ACTIVE SPEAKER");    // untouched default

    Config d;
    d.apply(parse_env("RESOLUTION=480\n"));
    CHECK(d.resolution == 720);
    CHECK(d.no_camera == NoCamera::Picture);      // default
    CHECK(d.apply(parse_env("VIDEO_ONLY=true\n")).empty() && d.no_camera == NoCamera::Skip);
    CHECK(d.apply(parse_env("VIDEO_ONLY=true\nNO_CAMERA=Picture\n")).empty() && d.no_camera == NoCamera::Picture);
    CHECK(d.apply(parse_env("NO_CAMERA=skip\n")).empty() && d.no_camera == NoCamera::Skip);
    CHECK(d.apply(parse_env("NO_CAMERA=avatar\n")).find("NO_CAMERA") != std::string::npos);

    Config e;
    CHECK(e.idle_mode == IdleMode::Hold && e.idle_after_ms == 5000 && e.idle_image == "idle.png");
    CHECK(e.apply(parse_env("IDLE=Transparent\nIDLE_AFTER_MS=3000\nIDLE_IMAGE=C:\\x\\logo.png\n")).empty());
    CHECK(e.idle_mode == IdleMode::Transparent && e.idle_after_ms == 3000 && e.idle_image == "C:\\x\\logo.png");
    CHECK(e.apply(parse_env("IDLE=image\n")).empty() && e.idle_mode == IdleMode::Image);
    CHECK(e.apply(parse_env("IDLE=sparkles\n")).find("IDLE") != std::string::npos);

    CHECK(normalize_meeting_id("123 4567 8901") == "12345678901");
    CHECK(normalize_meeting_id("123-456-7890") == "1234567890");
    CHECK(normalize_meeting_id("12345").empty());
    CHECK(normalize_meeting_id("12345678a").empty());
}

static void test_director()
{
    SpeakerDirector d({600, 2000, -45.0});
    std::set<uint32_t> ok = {1, 2, 3};
    auto el = [&](uint32_t id) { return ok.count(id) > 0; };

    CHECK(d.update({}, el, 0) == 0);                          // nobody yet
    CHECK(d.update({{1, -60.0}}, el, 100) == 0);              // too quiet
    CHECK(d.update({{1, -20.0}}, el, 200) == 1);              // first talker shown at once
    CHECK(d.update({{1, -20.0}, {2, -10.0}}, el, 300) == 1);  // 2 louder, timer starts
    CHECK(d.update({{2, -10.0}}, el, 1000) == 1);             // 700ms candidate but hold not done
    CHECK(d.update({{2, -10.0}}, el, 2300) == 2);             // hold done (2100ms) -> switch
    CHECK(d.update({}, el, 5000) == 2);                       // silence keeps speaker
    CHECK(d.update({{3, -10.0}}, el, 5100) == 2);             // new candidate
    CHECK(d.update({{1, -10.0}}, el, 5600) == 2);             // candidate changed -> timer restarts
    CHECK(d.update({{1, -10.0}}, el, 6100) == 2);             // only 500ms for 1
    CHECK(d.update({{1, -10.0}}, el, 6250) == 1);             // 650ms -> switch
    CHECK(d.update({{1, -10.0}, {3, -5.0}}, el, 6300) == 1);  // short blip from 3...
    CHECK(d.update({{1, -10.0}}, el, 6400) == 1);             // ...cancelled
    ok.erase(1);                                              // speaker turns camera off
    CHECK(d.update({{2, -30.0}}, el, 6500) == 2);             // immediate cut to someone talking
    ok.erase(2);
    CHECK(d.update({}, el, 6600) == 0);                       // nobody eligible
    CHECK(d.update({{9, -5.0}}, el, 6700) == 0);              // ineligible person ignored
}

static void test_director_idle()
{
    SpeakerDirector d({600, 2000, -45.0, 5000});
    auto el = [](uint32_t) { return true; };
    CHECK(d.update({{1, -20.0}}, el, 1000) == 1);
    CHECK(d.update({{1, -20.0}}, el, 3000) == 1);             // still talking
    CHECK(d.update({}, el, 7900) == 1);                       // 4.9 s of silence: stay
    CHECK(d.update({}, el, 8000) == 0);                       // 5 s: go idle
    CHECK(d.update({{2, -20.0}}, el, 8100) == 2);             // next talker shown at once
    CHECK(d.update({{1, -20.0}, {2, -10.0}}, el, 9000) == 2);
    CHECK(d.update({}, el, 13900) == 2);                      // 4.9 s after last voice
    CHECK(d.update({}, el, 14100) == 0);

    SpeakerDirector h({600, 2000, -45.0, 0});                 // hold mode: never idle
    CHECK(h.update({{1, -20.0}}, el, 0) == 1);
    CHECK(h.update({}, el, 600000) == 1);
}

static void test_idle_frame()
{
    int w = 0, hgt = 0;
    output_size(1080, w, hgt); CHECK(w == 1920 && hgt == 1080);
    output_size(360, w, hgt);  CHECK(w == 640 && hgt == 360);
    output_size(999, w, hgt);  CHECK(w == 1280 && hgt == 720);

    BgraImage none;
    BgraImage t = make_idle_frame(IdleMode::Transparent, 64, 36, none);
    CHECK(t.width == 64 && t.height == 36 && t.pixels.size() == 64u * 36 * 4);
    CHECK(std::all_of(t.pixels.begin(), t.pixels.end(), [](uint8_t v) { return v == 0; }));

    BgraImage b = make_idle_frame(IdleMode::Black, 64, 36, none);
    CHECK(b.pixels[3] == 255 && b.pixels[0] == 0 && b.pixels[b.pixels.size() - 1] == 255);
    BgraImage fb = make_idle_frame(IdleMode::Image, 64, 36, none);   // missing image -> black
    CHECK(fb.pixels[3] == 255);

    // 2x2 opaque red square image -> letterboxed into 64x36: centred 36x36, sides transparent.
    BgraImage red;
    red.width = 2; red.height = 2;
    for (int i = 0; i < 4; ++i) { red.pixels.push_back(0); red.pixels.push_back(0); red.pixels.push_back(255); red.pixels.push_back(255); }
    BgraImage im = make_idle_frame(IdleMode::Image, 64, 36, red);
    auto px = [&](int x, int y) { return &im.pixels[(static_cast<size_t>(y) * 64 + x) * 4]; };
    CHECK(px(0, 18)[3] == 0);                                  // left bar transparent
    CHECK(px(63, 18)[3] == 0);                                 // right bar transparent
    CHECK(px(32, 18)[3] == 255 && px(32, 18)[2] == 255 && px(32, 18)[0] == 0);   // red, opaque
    CHECK(px(14, 0)[3] == 255 && px(49, 35)[3] == 255);         // image spans x 14..49
    CHECK(px(13, 0)[3] == 0 && px(50, 35)[3] == 0);
}

static void test_speaker_card()
{
    CHECK(name_initials("Alex Morgan") == "AM");
    CHECK(name_initials("  cher ") == "C");
    CHECK(name_initials("Mary Ann van Dyke") == "MD");
    CHECK(name_initials("Alex Morgan (he/him)") == "AM");
    CHECK(name_initials("alex's iPhone") == "AI");
    CHECK(name_initials("\xC3\x89lise Brown") == "\xC3\x89" "B");   // Élise
    CHECK(name_initials("") == "?" && name_initials("(  )") == "?");
    CHECK(name_initials("+1 412-555-0100") == kPhoneGlyph);
    CHECK(name_initials("Room 2") == "R2");
    CHECK(name_initials("Alex Morgan | Acme") == "AM");
    CHECK(name_initials("Alex Morgan - Board") == "AM");
    CHECK(name_initials("Alex Morgan [Host]") == "AM");
    CHECK(name_initials("\xF0\x9F\x8E\x89 Alex Morgan") == "AM");            // emoji skipped
    CHECK(name_initials("\xE2\x80\x9C" "Alex\xE2\x80\x9D Morgan") == "AM");    // curly quotes dropped
    CHECK(name_initials("'Alex' \"Morgan\"") == "AM");
    CHECK(name_initials("Alex\xC2\xA0Morgan") == "AM");                     // no-break space
    CHECK(name_initials("\xC0\xAF Alex") == "A");                           // invalid UTF-8 skipped
    uint8_t a[3], b[3];
    accent_for("Alex Morgan", a);
    accent_for("Alex Morgan", b);
    CHECK(a[0] == b[0] && a[1] == b[1] && a[2] == b[2]);    // stable per name

    const int W = 320, H = 180;
    const CardLayout L = card_layout(W, H);
    CHECK(L.radius == 36 && L.cx == 160 && L.cy == 76);
    CHECK(L.name_top > L.cy + L.radius && L.name_top + L.name_px < H);
    auto px = [](const BgraImage &im, int x, int y) { return &im.pixels[(static_cast<size_t>(y) * im.width + x) * 4]; };

    // No picture: accent disc, dark opaque background, initials centred on the disc.
    CardParts cp;
    cp.accent[0] = 10; cp.accent[1] = 200; cp.accent[2] = 30;
    cp.initials.width = 10; cp.initials.height = 20;                 // a 4x8 white block of "ink"...
    cp.initials.pixels.assign(10 * 20 * 4, 255);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 10; ++x)
            if (!(x >= 2 && x < 6 && y >= 4 && y < 12)) cp.initials.pixels[(y * 10 + x) * 4 + 3] = 0;
    BgraImage c = make_speaker_card(W, H, cp);
    CHECK(c.width == W && c.height == H && c.pixels.size() == static_cast<size_t>(W) * H * 4);
    bool opaque = true;
    for (size_t i = 3; i < c.pixels.size(); i += 4) opaque = opaque && c.pixels[i] == 255;
    CHECK(opaque);
    CHECK(px(c, 0, 0)[0] < 60 && px(c, 0, 0)[1] < 60);               // dark corner
    CHECK(px(c, 160 + 30, 76)[1] == 200 && px(c, 160 + 30, 76)[0] == 10);   // inside disc = accent
    CHECK(px(c, 160 + 45, 76)[1] < 60);                              // outside disc = background
    CHECK(px(c, 158, 76)[0] == 255 && px(c, 161, 79)[2] == 255);     // ...ink block lands on 158..161 x 72..79
    CHECK(px(c, 157, 76)[0] == 10 && px(c, 162, 76)[0] == 10);

    // With a picture: left half red, right half blue -> cropped into the circle.
    CardParts pp;
    pp.avatar.width = 200; pp.avatar.height = 100;                    // wide: centre square is used
    pp.avatar.pixels.resize(200 * 100 * 4);
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 200; ++x) {
            uint8_t *q = &pp.avatar.pixels[(y * 200 + x) * 4];
            q[0] = x < 100 ? 0 : 255; q[1] = 0; q[2] = x < 100 ? 255 : 0; q[3] = 255;
        }
    pp.name.width = 40; pp.name.height = 10;
    pp.name.pixels.assign(40 * 10 * 4, 255);                         // solid white "name"
    BgraImage p2 = make_speaker_card(W, H, pp);
    CHECK(px(p2, 160 - 20, 76)[2] == 255 && px(p2, 160 - 20, 76)[0] == 0);   // left = red
    CHECK(px(p2, 160 + 20, 76)[0] == 255 && px(p2, 160 + 20, 76)[2] == 0);   // right = blue
    CHECK(px(p2, 160, 76 - 30)[1] == 0);                              // no accent green: it's the picture
    CHECK(px(p2, 160, L.name_top + 5)[0] == 255 && px(p2, 140, L.name_top)[0] == 255);   // name centred
    CHECK(px(p2, 139, L.name_top + 5)[0] < 60 && px(p2, 180, L.name_top + 5)[0] < 60);

    // Big picture gets box-shrunk first; still the right colours.
    pp.avatar.width = 2000; pp.avatar.height = 2000;
    pp.avatar.pixels.assign(2000u * 2000 * 4, 255);
    BgraImage p3 = make_speaker_card(W, H, pp);
    CHECK(px(p3, 160, 76)[0] == 255 && px(p3, 160, 76)[1] == 255);

    BgraImage t;
    CHECK(!render_text("x", 0, 10, false, t) && t.empty());           // bad size
}

static BgraImage mask(int w, int h, uint8_t a)
{
    BgraImage m;
    m.width = w;
    m.height = h;
    m.pixels.assign(static_cast<size_t>(w) * h * 4, 255);
    for (size_t i = 3; i < m.pixels.size(); i += 4) m.pixels[i] = a;
    return m;
}

static const uint8_t *px(const BgraImage &im, int x, int y)
{
    return &im.pixels[(static_cast<size_t>(y) * im.width + x) * 4];
}

static void test_chat()
{
    // Settings (a UTF-8 BOM at the start doesn't hide the first key)
    CHECK(parse_env("\xEF\xBB\xBF" "CHAT=source\n").count("CHAT") == 1);
    Config c;
    CHECK(c.chat_mode == ChatMode::Off && c.chat_show_ms == 12000 && c.chat_max == 3 && c.chat_private);
    std::string p = c.apply(parse_env("CHAT=Overlay\nCHAT_SHOW_SECONDS=5\nCHAT_MAX=2\nCHAT_PRIVATE=false\n"));
    CHECK(p.empty() && c.chat_mode == ChatMode::Overlay && c.chat_show_ms == 5000 && c.chat_max == 2 && !c.chat_private);
    Config c2;
    p = c2.apply(parse_env("CHAT=popup\nCHAT_MAX=20\nCHAT_SHOW_SECONDS=1\n"));
    CHECK(p.find("CHAT ") != std::string::npos && p.find("CHAT_MAX") != std::string::npos &&
          p.find("CHAT_SHOW_SECONDS") != std::string::npos);
    CHECK(c2.chat_mode == ChatMode::Off && c2.chat_max == 3 && c2.chat_show_ms == 12000);
    Config c3;
    p = c3.apply(parse_env("CHAT=source\nNDI_NAME=FEED\nCHAT_NDI_NAME=FEED\n"));
    CHECK(c3.chat_mode == ChatMode::Source && c3.chat_ndi_name == "FEED CHAT" && !p.empty());
    Config c4;
    c4.apply(parse_env("CHAT=source\n"));
    CHECK(c4.chat_ndi_name == "ZOOM CHAT" && c4.chat_zoom == 100);
    Config c5;
    CHECK(c5.apply(parse_env("CHAT_ZOOM=150%\n")).empty() && c5.chat_zoom == 150);
    CHECK(!c5.apply(parse_env("CHAT_ZOOM=400\n")).empty() && c5.chat_zoom == 150);
    CHECK(!c5.apply(parse_env("CHAT_ZOOM=big\n")).empty() && c5.chat_zoom == 150);

    // Layout scales with the height.
    const ChatLayout L = chat_layout(1280, 720), L2 = chat_layout(1920, 1080);
    CHECK(L.width == 461 && L.margin == 22 && L.avatar_r == 19);
    CHECK(std::abs(L2.width - L.width * 3 / 2) <= 1 && L.text_max_w > 300 && L.text_x + L.text_max_w <= L.width);
    // CHAT_ZOOM: everything grows; a huge zoom still fits the frame width.
    const ChatLayout Z = chat_layout(1280, 720, 1.5), Zmax = chat_layout(1280, 720, 3.0);
    CHECK(std::abs(Z.width - 692) <= 1 && std::abs(Z.text_px - L.text_px * 3 / 2) <= 1 && Z.avatar_r > L.avatar_r);
    CHECK(Zmax.width == 1280 - 2 * Zmax.margin && Zmax.text_x + Zmax.text_max_w <= Zmax.width);
    CHECK(chat_layout(1280, 720, 1.0).width == L.width);

    // Bubble: rounded transparent corners, dark see-through body, opaque avatar circle.
    ChatBubbleParts bp;
    bp.name = mask(120, 23, 255);
    bp.text = mask(300, 56, 255);
    bp.initials = mask(20, 20, 255);
    const BgraImage b = make_chat_bubble(L, bp);
    CHECK(b.width == L.width && b.height == 2 * L.pad + 23 + L.line_gap + 56);
    CHECK(px(b, 0, 0)[3] == 0 && px(b, b.width - 1, b.height - 1)[3] == 0);
    CHECK(px(b, b.width - 20, b.height / 2)[3] == 224 && px(b, b.width - 20, b.height / 2)[2] < 60);
    const uint8_t *av = px(b, L.pad + 3, L.pad + L.avatar_r);   // inside the circle, left of the initials
    CHECK(av[3] == 255 && av[0] == bp.accent[0] && av[1] == bp.accent[1] && av[2] == bp.accent[2]);
    ChatBubbleParts sp;   // short message: at least the avatar's height
    sp.text = mask(40, 10, 255);
    CHECK(make_chat_bubble(L, sp).height == 2 * L.pad + 2 * L.avatar_r);

    // Feed timing: fade in, hold, fade out, gone.
    ChatFeed::Settings fs;
    fs.show_ms = 1000;
    fs.max_shown = 2;
    ChatFeed f(fs);
    f.add("a", mask(10, 10, 255), 0);
    CHECK(f.visible(0).size() == 1 && f.visible(0)[0].opacity == 0 && f.animating(0));
    auto v = f.visible(300);
    CHECK(v.size() == 1 && v[0].opacity == 1 && v[0].grow == 1 && !f.animating(500));
    v = f.visible(1300);
    CHECK(v.size() == 1 && v[0].opacity > 0.4 && v[0].opacity < 0.6 && f.animating(1300));
    CHECK(f.visible(1600).empty() && f.empty());
    // More than max_shown: the oldest fades out straight away; ids replace / remove.
    f.add("1", mask(10, 10, 255), 2000);
    f.add("2", mask(10, 10, 255), 2000);
    f.add("3", mask(10, 10, 255), 2000);
    v = f.visible(2300);
    CHECK(v.size() == 3 && v[0].opacity < 0.6 && v[1].opacity == 1 && v[2].opacity == 1);
    CHECK(f.visible(2700).size() == 2);
    const uint64_t ver = f.version();
    CHECK(f.replace("2", mask(12, 12, 255)) && f.version() != ver && f.visible(2700)[0].bubble->width == 12);
    CHECK(!f.replace("nope", mask(1, 1, 255)) && f.remove("3", 2700) && !f.remove("3", 2700));
    v = f.visible(3000);
    CHECK(v.size() == 2 && v[1].grow < 1);
    f.add("n", mask(10, 10, 255), 3000);
    f.add("n", mask(14, 14, 255), 3100);   // same id again while it's up = edit
    v = f.visible(3100);
    CHECK(v.size() == 3 && v[2].bubble->width == 14);

    // Stack: newest at the bottom-left, one gap between bubbles.
    ChatFeed g;
    g.add("x", mask(461, 60, 255), 0);
    g.add("y", mask(461, 40, 255), 0);
    const ChatSprite s = compose_chat(1280, 720, L, g.visible(1000));
    CHECK(s.x == 22 && s.y + s.image.height == 720 - 22 && s.image.height == 60 + L.gap + 40);
    CHECK(px(s.image, 5, s.image.height - 1)[3] == 255 && px(s.image, 5, 61)[3] == 0);
    CHECK(compose_chat(1280, 720, L, {}).image.empty());
    // Halfway through the pop-up the new bubble is part-transparent and lower down.
    ChatFeed g2;
    g2.add("x", mask(461, 60, 255), 0);
    const ChatSprite mid = compose_chat(1280, 720, L, g2.visible(100));
    CHECK(!mid.image.empty() && mid.y > 720 - 22 - 60 && px(mid.image, 5, 0)[3] < 255);
    // ...and never overlaps the bubble above it.
    ChatFeed g3;
    g3.add("x", mask(461, 60, 255), 0);
    g3.add("y", mask(461, 40, 255), 1000);
    for (int t : {1010, 1075, 1150, 1300}) {
        const ChatSprite m3 = compose_chat(1280, 720, L, g3.visible(t));
        // Down one column: 60 rows of the old bubble, the gap, then (some of) the new one.
        std::vector<int> runs;
        bool on = false;
        for (int yy = 0; yy < m3.image.height; ++yy) {
            const bool o = px(m3.image, 5, yy)[3] > 0;
            if (runs.empty() || o != on) runs.push_back(0);
            on = o;
            ++runs.back();
        }
        if (!runs.empty() && px(m3.image, 5, 0)[3] == 0 && runs[0] <= 1) runs.erase(runs.begin());   // even-row padding
        CHECK(m3.y + m3.image.height <= 720);
        CHECK(runs.size() == 3 && runs[0] == 60 && runs[1] == L.gap && runs[2] <= 40);
    }

    // Fit to a half-size frame: half the size, same corner.
    const ChatSprite small = fit_sprite(s, 1280, 720, 640, 360);
    CHECK(small.image.width == (s.image.width / 2 + 1) / 2 * 2 || small.image.width == s.image.width / 2);
    CHECK(std::abs(small.x - 11) <= 1 && std::abs(360 - (small.y + small.image.height) - 11) <= 2);
    CHECK(fit_sprite(s, 1280, 720, 1280, 720).image.width == s.image.width);

    // YUV conversion and blending.
    ChatSprite one;
    one.x = 2;
    one.y = 2;
    one.image = mask(2, 2, 255);   // white
    YuvSprite y = to_yuv_sprite(one, true);
    CHECK(y.w == 2 && y.h == 2 && y.y_plane[0] == 235 && y.u[0] == 128 && y.v[0] == 128 && y.ca[0] == 255);
    for (size_t i = 0; i < one.image.pixels.size(); i += 4) {   // pure red
        one.image.pixels[i] = 0;
        one.image.pixels[i + 1] = 0;
        one.image.pixels[i + 2] = 255;
    }
    y = to_yuv_sprite(one, true);
    CHECK(y.y_plane[0] == 63 && y.v[0] == 240 && std::abs(y.u[0] - 102) <= 1);
    CHECK(to_yuv_sprite(one, false).y_plane[0] == 81);   // BT.601
    std::vector<uint8_t> yp(16, 16), up(4, 128), vp(4, 128);   // 4x4 black frame
    blend_i420(yp.data(), up.data(), vp.data(), 4, 4, y);
    CHECK(yp[0] == 16 && yp[2 * 4 + 2] == 63 && yp[3 * 4 + 3] == 63 && vp[3] == 240 && vp[0] == 128);
    ChatSprite half = one;
    for (size_t i = 3; i < half.image.pixels.size(); i += 4) half.image.pixels[i] = 128;
    std::vector<uint8_t> yp2(16, 16), up2(4, 128), vp2(4, 128);
    blend_i420(yp2.data(), up2.data(), vp2.data(), 4, 4, to_yuv_sprite(half, true));
    CHECK(std::abs(yp2[2 * 4 + 2] - 40) <= 1 && std::abs(vp2[3] - 184) <= 1);
    one.x = 3;   // odd / off-frame positions are clamped safely
    one.y = 3;
    blend_i420(yp.data(), up.data(), vp.data(), 4, 4, to_yuv_sprite(one, true));
    std::vector<uint8_t> frame(4 * 4 * 4, 0);   // transparent BGRA
    one.x = 1;
    one.y = 1;
    blend_bgra(frame.data(), 4, 4, 16, half);
    one.image = half.image;
    blend_bgra(frame.data(), 4, 4, 16, one);
    CHECK(frame[(1 * 4 + 1) * 4 + 2] == 255 && frame[(1 * 4 + 1) * 4 + 3] == 128 && frame[3] == 0);

    // Log text
    CHECK(chat_log_text("  hi\n\nthere\tyou  ") == "hi there you");
    CHECK(chat_log_text("abcdef", 3) == "abc\xE2\x80\xA6");
    CHECK(chat_log_text("\xC3\xA9\xC3\xA9\xC3\xA9", 2) == "\xC3\xA9\xC3\xA9\xE2\x80\xA6");
    CHECK(chat_log_text("") .empty());
}

static void test_levels_and_pattern()
{
    std::vector<int16_t> loud(960, 16384), quiet(960, 0);
    CHECK(std::fabs(AudioLevels::rms_db(loud.data(), loud.size()) + 6.02) < 0.1);
    CHECK(AudioLevels::rms_db(quiet.data(), quiet.size()) <= -99.0);

    AudioLevels lv;
    lv.feed(5, loud.data(), 480, 2, 1000);
    lv.feed(6, quiet.data(), 480, 2, 1000);
    auto snap = lv.snapshot(1100);
    CHECK(snap.size() == 2 && snap[5] > -7.0 && snap[6] < -90.0);
    lv.feed(5, quiet.data(), 480, 2, 1110);                  // slow release
    CHECK(lv.snapshot(1120)[5] > -25.0);
    CHECK(lv.snapshot(2000).empty());                         // stale -> dropped

    I420Image img;
    render_test_pattern(img, 1280, 720, 0);
    CHECK(img.y.size() == 1280u * 720 && img.u.size() == 640u * 360 && img.v.size() == 640u * 360);
    CHECK(img.y[10] == 180);                                  // white bar, top-left
    std::vector<int16_t> pcm;
    double ph = 0;
    render_tone(pcm, 1600, 48000, ph);
    CHECK(pcm.size() == 3200);
    CHECK(std::fabs(AudioLevels::rms_db(pcm.data(), pcm.size()) + 23.0) < 0.2);  // -20 dBFS peak sine
}

static void test_settings_form()
{
    // Every field has a value, and the values read back through Config unchanged.
    const Config dflt;
    const auto v0 = config_values(dflt);
    for (const FieldDef &f : settings_fields()) {
        CHECK(v0.count(f.key) == 1);
        CHECK(f.group >= 0 && f.group < static_cast<int>(settings_groups().size()));
        if (f.kind == FieldKind::Choice) {
            bool listed = false;
            for (const FieldChoice &c : f.choices) listed |= v0.at(f.key) == c.value;
            CHECK(listed);
        }
    }
    CHECK(v0.at("SILENCE_DB") == "-45" && v0.at("CHAT_SHOW_SECONDS") == "12" && v0.at("SEND_AUDIO") == "true");

    const std::string env =
        "\xEF\xBB\xBF# my settings\r\n"
        "ZOOM_SDK_CLIENT_ID=abc\r\n"
        "ZOOM_SDK_CLIENT_SECRET=s3cret #x\r\n"
        "SWITCH_DELAY_MS=600     # someone must be the loudest\r\n"
        "VIDEO_ONLY=true\r\n"
        "  export BOT_NAME=\"Old Bot\"\r\n";
    Config c;
    c.apply(parse_env(env));
    auto v = config_values(c);
    CHECK(v.at("NO_CAMERA") == "skip" && v.at("BOT_NAME") == "Old Bot");
    v["SWITCH_DELAY_MS"] = "800";
    v["BOT_NAME"] = "SimpleSpeaker Feed 2";
    v["NO_CAMERA"] = "picture";            // default, but VIDEO_ONLY=true would win -> must be written
    v["MEETING_ID"] = "123 4567 8901";
    v["MEETING_PASSCODE"] = "a #1";        // needs quotes
    v["CHAT"] = "off";                     // default and absent: not written
    const std::string out = update_env_text(env, v);
    CHECK(out.compare(0, 3, "\xEF\xBB\xBF") == 0);
    CHECK(out.find("SWITCH_DELAY_MS=800     # someone must be the loudest\r\n") != std::string::npos);
    CHECK(out.find("  export BOT_NAME=SimpleSpeaker Feed 2\r\n") != std::string::npos);
    CHECK(out.find("ZOOM_SDK_CLIENT_SECRET=s3cret #x\r\n") != std::string::npos);   // untouched
    CHECK(out.find("ZOOM_SDK_CLIENT_ID=abc\r\n") != std::string::npos);
    CHECK(out.find("\r\n\r\n# Saved by the settings window\r\n") != std::string::npos);
    CHECK(out.find("NO_CAMERA=picture\r\n") != std::string::npos);
    CHECK(out.find("MEETING_PASSCODE=\"a #1\"\r\n") != std::string::npos);
    CHECK(out.find("CHAT=") == std::string::npos && out.find("RESOLUTION") == std::string::npos);
    Config back;
    CHECK(back.apply(parse_env(out)).empty());
    CHECK(config_values(back) == v);
    CHECK(back.client_secret == "s3cret");
    // Saving again changes nothing and adds no second header.
    CHECK(update_env_text(out, v) == out);
    // A comment after a value that becomes empty or quoted moves to its own line.
    const std::string cm = "IDLE_IMAGE=idle.png   # next to the exe\nBOT_NAME=Bot  # shown in Zoom\n";
    const std::string cm2 = update_env_text(cm, {{"IDLE_IMAGE", ""}, {"BOT_NAME", "Feed #2"}});
    CHECK(cm2 == "# next to the exe\nIDLE_IMAGE=\n# shown in Zoom\nBOT_NAME=\"Feed #2\"\n");
    const auto cmv = parse_env(cm2);
    CHECK(cmv.at("IDLE_IMAGE").empty() && cmv.at("BOT_NAME") == "Feed #2");
    // Plain LF file without a final newline; empty file.
    const std::string lf = update_env_text("CHAT_MAX=3", {{"CHAT_MAX", "5"}});
    CHECK(lf == "CHAT_MAX=5\n");
    const std::string fresh = update_env_text("", {{"MEETING_ID", "987654321"}, {"CHAT_MAX", "3"}});
    CHECK(fresh == "# Saved by the settings window\nMEETING_ID=987654321\n");
    CHECK(env_value_text(" x") == "\" x\"" && env_value_text("'q'") == "\"'q'\"" && env_value_text("a\nb") == "ab");

    std::string k, cd, t;
    CHECK(parse_status_line("@@meeting\tlive\tIn meeting 123\r", k, cd, t) && k == "meeting" && cd == "live" &&
          t == "In meeting 123");
    CHECK(parse_status_line("@@speaker\t\tAlex Morgan", k, cd, t) && cd.empty() && t == "Alex Morgan");
    CHECK(!parse_status_line("12:00:00.000 INFO  hi", k, cd, t) && !parse_status_line("@@x", k, cd, t));
}

static void test_ui_model()
{
    using ui::Phase;
    CHECK(ui::phase_for("", false, false) == Phase::Idle);
    CHECK(ui::phase_for("failed", false, false) == Phase::Failed);
    CHECK(ui::phase_for("starting", true, false) == Phase::Starting);
    CHECK(ui::phase_for("joining", true, false) == Phase::Starting);
    CHECK(ui::phase_for("in_meeting", true, false) == Phase::Starting);
    CHECK(ui::phase_for("waiting_permission", true, false) == Phase::Waiting);
    CHECK(ui::phase_for("waiting_room", true, false) == Phase::Waiting);
    CHECK(ui::phase_for("live", true, false) == Phase::Live);
    CHECK(ui::phase_for("leaving", true, false) == Phase::Leaving);
    CHECK(ui::phase_for("starting", true, true) == Phase::Starting);
    CHECK(ui::phase_for("test", true, true) == Phase::Test);
    CHECK(std::string(ui::pill_text(Phase::Live)) == "LIVE" && std::string(ui::pill_text(Phase::Idle)).empty());
    CHECK(ui::hint_for("waiting_room", "Feed").find("\xE2\x80\x9C" "Feed\xE2\x80\x9D") != std::string::npos);
    CHECK(ui::hint_for("live", "Feed").empty());

    auto v = ui::showing_view("video", "Jane Doe");
    CHECK(v.person && v.title == "Jane Doe" && v.initials == "JD" && v.subtitle == "Camera on");
    v = ui::showing_view("card", "Sam Lee");
    CHECK(v.person && v.title == "Sam Lee" && v.subtitle.find("profile picture") != std::string::npos);
    v = ui::showing_view("hold", "Keeping the last picture");
    CHECK(!v.person && v.title == "Nobody is talking" && v.subtitle == "Keeping the last picture");
    v = ui::showing_view("", "");
    CHECK(!v.person && !v.title.empty());
    CHECK(ui::showing_event("video", "Jane Doe") == "Showing Jane Doe");
    CHECK(ui::showing_event("card", "Sam Lee") == "Showing Sam Lee (profile picture)");
    CHECK(ui::showing_event("idle", "Showing black") == "Nobody talking (showing black)");
    CHECK(ui::showing_event("test", "Test pattern").empty());

    CHECK(ui::pretty_meeting_id("812345678") == "812 345 678");
    CHECK(ui::pretty_meeting_id("8123456789") == "812 345 6789");
    CHECK(ui::pretty_meeting_id("81234567890") == "812 3456 7890");
    CHECK(ui::pretty_meeting_id("812 3456") == "812 3456");
    CHECK(ui::format_elapsed(0) == "0:00:00" && ui::format_elapsed(2530999) == "0:42:10" &&
          ui::format_elapsed(3723000) == "1:02:03" && ui::format_elapsed(-5) == "0:00:00");

    CHECK(ui::parse_theme("Dark") == ui::Theme::Dark && ui::parse_theme("light") == ui::Theme::Light &&
          ui::parse_theme("whatever") == ui::Theme::System);
    CHECK(ui::theme_is_dark(ui::Theme::System, true) && !ui::theme_is_dark(ui::Theme::Light, true) &&
          ui::theme_is_dark(ui::Theme::Dark, false));
    CHECK(std::string(ui::theme_text(ui::parse_theme("dark"))) == "dark");
    // Text stays readable on its background in both themes.
    for (bool dark : {false, true}) {
        const ui::Palette &p = ui::palette(dark);
        auto lum = [](uint32_t c) {
            auto ch = [](double x) { x /= 255; return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
            return 0.2126 * ch((c >> 16) & 255) + 0.7152 * ch((c >> 8) & 255) + 0.0722 * ch(c & 255);
        };
        auto contrast = [&](uint32_t a, uint32_t b) {
            const double x = lum(a), y = lum(b);
            return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
        };
        CHECK(contrast(p.text, p.card) > 7 && contrast(p.text, p.bg) > 7 && contrast(p.sub, p.card) > 4.5);
        CHECK(contrast(p.accent_text, p.accent) > 3 && contrast(p.live_fg, p.live_bg) > 4.5 &&
              contrast(p.err_fg, p.err_bg) > 4.5 && contrast(p.wait_fg, p.wait_bg) > 4.5);
    }

    Config c;
    CHECK(c.apply({{"THEME", "dark"}}).empty() && c.theme == "dark");
    CHECK(!c.apply({{"THEME", "purple"}}).empty() && c.theme == "dark");
}

static void test_user_auth()
{
    using namespace user_auth;
    // RFC 7636 appendix B.
    CHECK(pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk") == "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    CHECK(url_encode("a b&c=d/~") == "a%20b%26c%3Dd%2F~");

    CHECK(normalize_service_url("https://ssf.example.workers.dev/") == "https://ssf.example.workers.dev");
    CHECK(normalize_service_url(" https://ssf.example.workers.dev ") == "https://ssf.example.workers.dev");
    CHECK(normalize_service_url("http://ssf.example.workers.dev").empty());   // https only
    CHECK(normalize_service_url("http://127.0.0.1:8787") == "http://127.0.0.1:8787");
    CHECK(normalize_service_url("https://x.dev/path").empty());
    CHECK(normalize_service_url("https://user@x.dev").empty());
    CHECK(normalize_service_url("off").empty() && normalize_service_url("").empty());

    Url u;
    CHECK(split_url("https://a.b.dev/v1/join?x=1#f", u) && u.https && u.host == "a.b.dev" && u.port == 443 &&
          u.path == "/v1/join?x=1");
    CHECK(split_url("http://127.0.0.1:8787", u) && !u.https && u.port == 8787 && u.path == "/");
    CHECK(!split_url("ftp://a", u) && !split_url("https://:80/", u) && !split_url("https://a:99999/", u));

    CHECK(login_url("https://s.dev", "CH", "st ate") == "https://s.dev/v1/login?state=st%20ate&code_challenge=CH");
    CHECK(token_body("c+1", "v") == "code=c%2B1&code_verifier=v");
    CHECK(join_body(12345678901ULL) == "meeting_number=12345678901");

    std::string code;
    const std::string st = "abcdefghijklmnop0123";
    CHECK(check_callback("GET /callback?code=xy%2Dz&state=" + st + " HTTP/1.1", st, code) == Callback::Code &&
          code == "xy-z");
    CHECK(check_callback("GET /callback?code=xy&state=other HTTP/1.1", st, code) == Callback::BadState && code.empty());
    CHECK(check_callback("GET /callback?error=access_denied&state=" + st + " HTTP/1.1", st, code) == Callback::Denied);
    CHECK(check_callback("GET /callback?state=" + st + " HTTP/1.1", st, code) == Callback::Denied);
    CHECK(check_callback("GET /favicon.ico HTTP/1.1", st, code) == Callback::Ignore);
    CHECK(check_callback("POST /callback?code=x&state=" + st + " HTTP/1.1", st, code) == Callback::Ignore);
    const std::string page = callback_page(false, "<b>Zoom</b> & co");
    CHECK(page.find("&lt;b&gt;Zoom&lt;/b&gt; &amp; co") != std::string::npos && page.find("<b>Zoom") == std::string::npos);

    Tokens t;
    std::string msg;
    CHECK(parse_token_reply(200, R"({"access_token":"A","refresh_token":"R","expires_in":3599,"scope":"x"})", t, msg) ==
              Reply::Ok &&
          t.access_token == "A" && t.refresh_token == "R" && t.expires_in == 3599);
    CHECK(parse_token_reply(200, R"({"access_token":"A"})", t, msg) == Reply::Error);
    CHECK(parse_token_reply(401, R"({"error":"signed_out","message":"Zoom says: Invalid Token!"})", t, msg) ==
              Reply::SignedOut &&
          msg == "Zoom says: Invalid Token!");
    CHECK(parse_token_reply(502, "oops", t, msg) == Reply::Error && msg.find("502") != std::string::npos);
    JoinTokens j;
    CHECK(parse_join_reply(200, R"({"jwt":"J.W.T","jwt_expires_in":7170,"obf_token":"O"})", j, msg) == Reply::Ok &&
          j.jwt == "J.W.T" && j.obf_token == "O" && j.jwt_expires_in == 7170);
    CHECK(parse_join_reply(409, R"({"error":"obf_unavailable","message":"Zoom says: not in meeting"})", j, msg) ==
              Reply::Wait &&
          msg == "Zoom says: not in meeting");
    CHECK(parse_join_reply(401, "{}", j, msg) == Reply::SignedOut && !msg.empty());
    CHECK(parse_join_reply(503, R"({"message":"not configured"})", j, msg) == Reply::Error && msg == "not configured");

    SavedUser s{"rt.1", "https://s.dev", 1700000000};
    SavedUser back;
    CHECK(parse(serialize(s), back) && back.refresh_token == "rt.1" && back.service == "https://s.dev" &&
          back.saved_at == 1700000000);
    CHECK(!parse("service=x\n", back));

    Config c;
    CHECK(c.apply({{"SIGN_IN_SERVICE", "off"}}).empty() && c.sign_in_service == "off");
}

int main()
{
    test_user_auth();
    test_settings_form();
    test_ui_model();
    test_sha_hmac_jwt();
    test_config();
    test_director();
    test_director_idle();
    test_idle_frame();
    test_speaker_card();
    test_chat();
    test_levels_and_pattern();
    if (g_fail == 0) std::printf("All tests passed.\n");
    return g_fail == 0 ? 0 : 1;
}
