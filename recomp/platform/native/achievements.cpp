/* achievements.cpp - RetroAchievements in casual mode (docs/NOTES.md "Achievements"; the game's names:
 * achievements_game.h). From the X-Men 2 port's platform/native/achievements.cpp (the same kit), with
 * the game's names moved to achievements_game.h.
 *
 * The client is rcheevos's rc_client (vendored, platform/native/external/rcheevos), on the game's
 * existing set for the Mega Drive cartridge, unchanged. RetroAchievements welcomes recomp and decomp
 * ports in casual mode with no approval: casual (softcore) only, never hardcore unlocks; the original
 * game's set as it is; and a User-Agent naming the program, "NAME/1.4 (Windows 11)" (with rcheevos's
 * own clause after it). Hardcore is switched off before anything is sent and never on.
 *
 * Casual mode is the one that allows savestates, rewind, cheats and slowdown, so every option of the
 * port, quick saves and rewind stay as they are with achievements on. Each seat of an online game has
 * its own login (or none): achievements are the seat's, read from its own copy of the game.
 *
 * What the conditions read: RetroAchievements addresses Mega Drive work RAM ($FF0000-$FFFFFF) as
 * $0000-$FFFF in the layout of the emulators its sets are made on (Genesis Plus GX's work_ram, which
 * keeps each 16-bit word in host order: the 68000's byte at A is at A^1 there, libretro.c
 * retro_get_memory_data; rcheevos consoleinfo.c maps no swap of its own). The port's RAM is native
 * storage, so each frame the conditions read the 68000 image the sync rows are made from
 * (ach_game_ram) at A^1, exported once per frame at the first read. Cartridge RAM ($10000-) reads
 * nothing: the cartridge has none.
 *
 * When: once per frame shown (after the frame's logic, as an emulator does after each frame it runs;
 * not a rollback's replay). Requests go out on threads of their own (http.cpp); their answers are
 * handed to rc_client on the game's thread here.
 *
 * Signing in: the launcher's Achievements tab, with the password once; the settings file's
 * [achievements] keeps the name and the token RetroAchievements gives back (never the password).
 *
 * Testing: BR_RA_FAKE=DIR answers every request from DIR/<r>.json (r = the request's `r=`), logs them
 * to DIR/requests.log (secrets masked), and lets a headless run sign in (tools/achievecheck.py).
 * Unlocks are logged as `[achievements] unlocked <id> "<title>" at frame F`. BR_RA_USER / BR_RA_TOKEN
 * sign in a run that has no settings file (netplay's seats); BR_RA_SKIP_RESTORE=1 is the save/rewind
 * negative control; BR_RA_HOST points rc_client at another server.
 */
#include "achievements.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/utsname.h>
#endif

#include "achievements_game.h"
#include "host_sdl.h"
#ifdef __ANDROID__
#include "android_host.h"
#endif
#include "http.h"
#include "options.h"

extern "C" {
#include "rc_client.h"
#include "rc_consoles.h"
#include "rhash/md5.h"
}

/* the badges' PNGs (stb_image v2.30, public domain / MIT, vendored in external/stb) */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

#include <atomic>
#include <filesystem>

namespace {

rc_client_t *s_client;
bool s_played, s_fake;
std::string s_fake_dir, s_hash, s_ua;
uint64_t s_frame;

uint8_t s_ram[0x10000];
bool s_ram_valid;

/* the notices on screen: a played run's, or a replay's drawn into its capture (BR_CAPTURE_NOTICES=1,
   host_sdl.cpp host_notice_into: release-video footage of a real unlock against the test server) */
bool notices_on(void)
{
    static const int capture = [] {
        const char *e = getenv(ACH_ENV("CAPTURE_NOTICES"));
        return e && *e && strcmp(e, "0") ? 1 : 0;
    }();
    return s_played || capture;
}

std::mutex s_mu;
std::vector<std::function<void()>> s_answers;   /* requests answered, for the game's thread */

/* counters */
uint64_t c_frames, c_requests, c_failed, c_unlocks, c_reads;
std::atomic<int> c_badges_fetched{ 0 }, c_badges_failed{ 0 }, c_badges_cached{ 0 };
int c_badges_shown;
const char *s_stage = "off";

const char *env(const char *name) { return getenv(name); }

void say(const char *l1, const char *l2 = nullptr, const char *l3 = nullptr)
{
    fprintf(stderr, ACH_LOG_TAG " %s%s%s%s%s\n", l1, l2 ? ": " : "", l2 ? l2 : "", l3 ? " - " : "", l3 ? l3 : "");
    if (!notices_on()) return;
    const char *lines[3] = { l1, l2, l3 };
    host_notice(lines, l3 ? 3 : l2 ? 2 : 1, 4000);
}

const char *ini_comment(void)
{
    return "RetroAchievements (casual mode): the launcher's Achievements tab signs in and out; the token is "
           "RetroAchievements' own, never your password";
}

std::string clean(const std::string &s)   /* one printable ASCII line */
{
    std::string o;
    for (char c : s) {
        if (c == '\r' || c == '\n') break;
        o += (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    size_t a = o.find_first_not_of(' ');
    return a == std::string::npos ? std::string() : o.substr(a);
}

/* ---- memory ------------------------------------------------------------------------------------ */

uint32_t RC_CCONV read_memory(uint32_t address, uint8_t *buffer, uint32_t n, rc_client_t *)
{
    if (!s_ram_valid) {
        ach_game_ram(s_ram);
        s_ram_valid = true;
    }
    c_reads++;
    /* BR_RA_LAYOUT_PLANT=1 (achievecheck.py's plant): the 68000's own byte order, the layout the sets were
       NOT made on, so the check's byte-order control is seen to catch it */
    static const uint32_t swap = [] {
        const char *p = getenv(ACH_ENV("RA_LAYOUT_PLANT"));
        return p && *p && strcmp(p, "0") ? 0u : 1u;
    }();
    uint32_t i = 0;
    for (; i < n; i++) {
        uint32_t a = address + i;
        if (a >= 0x10000u) break;   /* cartridge RAM: none */
        buffer[i] = s_ram[a ^ swap];
    }
    return i;
}

/* ---- the server -------------------------------------------------------------------------------- */

std::string post_param(const std::string &post, const char *key)
{
    std::string k = std::string(key) + "=";
    size_t at = 0;
    while (at < post.size()) {
        size_t e = post.find('&', at);
        if (e == std::string::npos) e = post.size();
        if (post.compare(at, k.size(), k) == 0) return post.substr(at + k.size(), e - at - k.size());
        at = e + 1;
    }
    return std::string();
}

HttpResult fake_answer(const std::string &url, const std::string &post)
{
    std::string r = post_param(post, "r");
    if (r.empty()) {   /* a GET: the request in the URL's query */
        size_t q = url.find('?');
        if (q != std::string::npos) r = post_param(url.substr(q + 1), "r");
    }
    HttpResult h;
    std::string logged = post;   /* no secrets in the log */
    for (const char *k : { "p=", "t=" }) {
        size_t at = logged.find(std::string("&") + k);
        if (at != std::string::npos) {
            size_t e = logged.find('&', at + 1);
            logged.replace(at + 3, (e == std::string::npos ? logged.size() : e) - at - 3, "*");
        }
    }
    if (FILE *f = fopen((s_fake_dir + "/requests.log").c_str(), "a")) {
        fprintf(f, "frame %llu %s\n", (unsigned long long)s_frame, logged.c_str());
        fclose(f);
    }
    FILE *f = fopen((s_fake_dir + "/" + r + ".json").c_str(), "rb");
    if (!f) {
        h.status = 200;
        h.body = "{\"Success\":false,\"Error\":\"the test server has no answer for r=" + r + "\"}";
        return h;
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) h.body.append(buf, n);
    fclose(f);
    h.status = 200;
    return h;
}

void deliver(const HttpResult &r, rc_client_server_callback_t callback, void *data)
{
    rc_api_server_response_t sr = {};
    if (r.status) {
        sr.body = r.body.c_str();
        sr.body_length = r.body.size();
        sr.http_status_code = r.status;
    } else {   /* no answer: rc_client retries these */
        sr.body = r.error.c_str();
        sr.body_length = r.error.size();
        sr.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    }
    if (r.status >= 400 || !r.status) c_failed++;
    callback(&sr, data);
}

void RC_CCONV server_call(const rc_api_request_t *req, rc_client_server_callback_t callback, void *data, rc_client_t *)
{
    c_requests++;
    std::string url = req->url ? req->url : "", post = req->post_data ? req->post_data : "";
    std::string ctype = req->content_type ? req->content_type : "application/x-www-form-urlencoded";
    if (s_fake) {
        HttpResult r = fake_answer(url, post);
        std::lock_guard<std::mutex> g(s_mu);
        s_answers.push_back([r, callback, data]() { deliver(r, callback, data); });
        return;
    }
    http_request_async(url, post, ctype, s_ua, [callback, data](HttpResult r) {
        std::lock_guard<std::mutex> g(s_mu);
        s_answers.push_back([r, callback, data]() { deliver(r, callback, data); });
    });
}

/* blocking, for the launcher's sign-in: answered before it returns */
void RC_CCONV server_call_now(const rc_api_request_t *req, rc_client_server_callback_t callback, void *data, rc_client_t *)
{
    std::string url = req->url ? req->url : "", post = req->post_data ? req->post_data : "";
    std::string ctype = req->content_type ? req->content_type : "application/x-www-form-urlencoded";
    deliver(s_fake ? fake_answer(url, post) : http_request(url, post, ctype, s_ua), callback, data);
}

void pump(void)
{
    std::vector<std::function<void()>> now;
    {
        std::lock_guard<std::mutex> g(s_mu);
        now.swap(s_answers);
    }
    for (auto &f : now) f();
}

void RC_CCONV log_message(const char *message, const rc_client_t *)
{
    fprintf(stderr, ACH_LOG_TAG " rcheevos: %s\n", message);
}

/* ---- badges ------------------------------------------------------------------------------------- */
/* Each achievement's badge (RetroAchievements' media server, 64x64 PNG; the user, 2026-12-13: "show the
   achievement images when you get achievements, like how RetroArch does it"): fetched once, when the set
   loads, into achievements/<badge>.png beside the program, one request a second on a thread of its own (a
   later session reads the cache); shown with the unlock at 32x32 game pixels, the height of the notice's
   three lines. The test server (BR_RA_FAKE) serves DIR/badges/<badge>.png and never the network. */
std::string badge_dir(void) { return options_exe_dir() + "/achievements"; }
std::string badge_path(const std::string &name) { return badge_dir() + "/" + name + ".png"; }

bool is_png(const std::string &b) { return b.size() > 8 && !memcmp(b.data(), "\x89PNG\r\n\x1a\n", 8); }

void fetch_badges(std::vector<std::pair<std::string, std::string>> want, bool fake, std::string fake_dir, std::string ua)
{
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(badge_dir()), ec);
    bool first = true;
    for (const auto &w : want) {
        const std::string dest = badge_path(w.first);
        if (std::filesystem::exists(std::filesystem::u8path(dest), ec)) { c_badges_cached++; continue; }
        std::string body;
        if (fake) {
            if (FILE *f = fopen((fake_dir + "/badges/" + w.first + ".png").c_str(), "rb")) {
                char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
                fclose(f);
            }
        } else {
            if (!first) std::this_thread::sleep_for(std::chrono::seconds(1));   /* paced: one a second */
            first = false;
            HttpResult r = http_request(w.second, "", "", ua);
            if (r.status == 200) body = r.body;
        }
        if (!is_png(body)) { c_badges_failed++; continue; }
        const std::string tmp = dest + ".tmp";   /* whole or not at all: the game reads it from another thread */
        if (FILE *f = fopen(tmp.c_str(), "wb")) {
            bool ok = fwrite(body.data(), 1, body.size(), f) == body.size();
            fclose(f);
            if (ok) std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(dest), ec);
            if (ok && !ec) c_badges_fetched++;
            else c_badges_failed++;
        }
    }
    fprintf(stderr, ACH_LOG_TAG " badges: %d fetched, %d already cached, %d not found\n", c_badges_fetched.load(),
            c_badges_cached.load(), c_badges_failed.load());
}

void start_badges(rc_client_t *client)
{
    std::vector<std::pair<std::string, std::string>> want;
    rc_client_achievement_list_t *list =
        rc_client_create_achievement_list(client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
    for (uint32_t b = 0; list && b < list->num_buckets; b++)
        for (uint32_t i = 0; i < list->buckets[b].num_achievements; i++) {
            const rc_client_achievement_t *a = list->buckets[b].achievements[i];
            if (a->id >= 101000001u || !a->badge_name[0]) continue;
            char url[256];
            if (rc_client_achievement_get_image_url(a, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, url, sizeof url) != RC_OK) continue;
            want.push_back({ a->badge_name, url });
        }
    if (list) rc_client_destroy_achievement_list(list);
    std::thread(fetch_badges, want, s_fake, s_fake_dir, s_ua).detach();
}

/* the badge as ARGB at 32x32 (a box filter from the PNG's size), or empty when it isn't cached (yet) */
std::vector<uint32_t> badge_pixels(const char *name)
{
    std::vector<uint32_t> out;
    std::string file;
    if (FILE *f = fopen(badge_path(name).c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) file.append(buf, n);
        fclose(f);
    }
    int w = 0, h = 0, comp = 0;
    unsigned char *px = file.empty() ? nullptr
                                     : stbi_load_from_memory((const stbi_uc *)file.data(), (int)file.size(), &w, &h, &comp, 4);
    if (!px) return out;
    const int S = 32;
    out.resize(S * S);
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            int x0 = x * w / S, x1 = std::max(x0 + 1, (x + 1) * w / S), y0 = y * h / S, y1 = std::max(y0 + 1, (y + 1) * h / S);
            uint64_t r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    const unsigned char *p = px + ((size_t)yy * w + xx) * 4;
                    r += (uint64_t)p[0] * p[3];
                    g += (uint64_t)p[1] * p[3];
                    b += (uint64_t)p[2] * p[3];
                    a += p[3];
                    n++;
                }
            uint32_t A = (uint32_t)(a / n);
            out[(size_t)y * S + x] = a ? A << 24 | (uint32_t)(r / a) << 16 | (uint32_t)(g / a) << 8 | (uint32_t)(b / a) : 0;
        }
    stbi_image_free(px);
    return out;
}

/* ---- events ------------------------------------------------------------------------------------- */

void RC_CCONV on_event(const rc_client_event_t *e, rc_client_t *client)
{
    char a[64], b[96];
    switch (e->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
        /* RetroAchievements' warning entries (101000001 up: "Warning: Unknown Emulator - Hardcore unlocks
           cannot be earned using this emulator", condition 1=1.300.) are no achievement: rc_client never
           sends them, but raises the event; announced, every signed-in player saw "ACHIEVEMENT UNLOCKED (0)"
           5 s into each session (found 2026-12-13 against game 168's real set). Casual mode is the port's
           anyway: logged only. */
        if (e->achievement->id >= 101000001u) {
            fprintf(stderr, ACH_LOG_TAG " set warning %u \"%s\" (not announced)\n", (unsigned)e->achievement->id,
                    e->achievement->title);
            break;
        }
        c_unlocks++;
        fprintf(stderr, ACH_LOG_TAG " unlocked %u \"%s\" at frame %llu\n", (unsigned)e->achievement->id,
                e->achievement->title, (unsigned long long)s_frame);
        snprintf(a, sizeof a, "ACHIEVEMENT UNLOCKED (%u)", (unsigned)e->achievement->points);
        if (notices_on()) {
            const char *lines[3] = { a, e->achievement->title, e->achievement->description };
            std::vector<uint32_t> badge = badge_pixels(e->achievement->badge_name);
            if (!badge.empty()) c_badges_shown++;
            fprintf(stderr, ACH_LOG_TAG " badge %s: %s\n", e->achievement->badge_name,
                    badge.empty() ? "not cached, the notice without it" : "shown");
            host_notice_image(lines, 3, 5000, badge.empty() ? nullptr : badge.data(), 32, 32);
        }
        break;
    case RC_CLIENT_EVENT_GAME_COMPLETED: {
        rc_client_user_game_summary_t s;
        rc_client_get_user_game_summary(client, &s);
        snprintf(b, sizeof b, "all %u achievements, %u points", (unsigned)s.num_core_achievements, (unsigned)s.points_core);
        say("GAME MASTERED (CASUAL)", b);
        break;
    }
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
        if (s_played) {
            snprintf(b, sizeof b, "%s %s", e->achievement->title, e->achievement->measured_progress);
            host_osd(b);
        }
        break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        say("RETROACHIEVEMENTS ERROR", e->server_error ? e->server_error->error_message : "");
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        say("RETROACHIEVEMENTS: NO CONNECTION", "unlocks are kept and sent when it is back");
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        say("RETROACHIEVEMENTS: CONNECTED AGAIN", "the unlocks kept were sent");
        break;
    default:   /* leaderboards are hardcore's, the challenge indicators have no picture here */
        break;
    }
}

void RC_CCONV on_game_loaded(int result, const char *error, rc_client_t *client, void *)
{
    if (result != RC_OK) {
        s_stage = "no set";
        if (result == RC_NO_GAME_LOADED || result == RC_NOT_FOUND)
            say("ACHIEVEMENTS", "RetroAchievements has no set for this ROM");
        else
            say("ACHIEVEMENTS: THE SET DID NOT LOAD", error ? error : rc_error_str(result));
        return;
    }
    s_stage = "playing";
    start_badges(client);   /* the badges into the cache, for the unlocks to come */
    rc_client_user_game_summary_t s;
    rc_client_get_user_game_summary(client, &s);
    char a[96];
    snprintf(a, sizeof a, "%u of %u unlocked (casual)", (unsigned)s.num_unlocked_achievements, (unsigned)s.num_core_achievements);
    const rc_client_game_t *g = rc_client_get_game_info(client);
    say("ACHIEVEMENTS", g && g->title ? g->title : "", a);
}

void RC_CCONV on_login(int result, const char *error, rc_client_t *client, void *)
{
    if (result != RC_OK) {
        s_stage = "not signed in";
        if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED)
            say("ACHIEVEMENTS: SIGN IN AGAIN", "in the launcher's Achievements tab");
        else
            say("ACHIEVEMENTS: NOT SIGNED IN", error ? error : rc_error_str(result));
        return;
    }
    s_stage = "loading the set";
    rc_client_begin_load_game(client, s_hash.c_str(), on_game_loaded, nullptr);
}

rc_client_t *new_client(rc_client_server_call_t call)
{
    rc_client_t *c = rc_client_create(read_memory, call);
    if (!c) return nullptr;
    rc_client_set_hardcore_enabled(c, 0);   /* casual mode only: the rule for ports, and ours */
    rc_client_set_encore_mode_enabled(c, 0);
    rc_client_set_unofficial_enabled(c, 0);
    rc_client_enable_logging(c, RC_CLIENT_LOG_LEVEL_WARN, log_message);
    if (const char *h = env(ACH_ENV("RA_HOST")); h && *h) rc_client_set_host(c, h);
    return c;
}

/* the system as RetroAchievements asks ports to name it: "Windows 11", "Windows 10; Wine",
   "Linux; Ubuntu 24.04.1 LTS" */
std::string os_for_agent(void)
{
#ifdef _WIN32
    std::string s = "Windows";
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    typedef LONG(WINAPI * RtlGetVersion_t)(OSVERSIONINFOW *);
    if (auto rgv = nt ? (RtlGetVersion_t)(void *)GetProcAddress(nt, "RtlGetVersion") : nullptr) {
        OSVERSIONINFOW v = {};
        v.dwOSVersionInfoSize = sizeof v;
        if (rgv(&v) == 0)   /* Windows 11 is 10.0 from build 22000 */
            s = v.dwMajorVersion == 10 && v.dwBuildNumber >= 22000 ? "Windows 11"
                : v.dwMajorVersion == 10                          ? "Windows 10"
                                                                  : "Windows " + std::to_string(v.dwMajorVersion);
    }
    if (nt && GetProcAddress(nt, "wine_get_version")) s += "; Wine";   /* Proton, a Steam Deck */
    return s;
#elif defined(__ANDROID__)
    std::string s = android_os_name();   /* "Android 16; the device": the system only */
    return s.substr(0, s.find(';'));
#else
    std::string s;
    if (FILE *f = fopen("/etc/os-release", "r")) {
        char line[256];
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "PRETTY_NAME=", 12)) {
                std::string v = line + 12;
                v.erase(std::remove(v.begin(), v.end(), '"'), v.end());
                s = clean(v);
            }
        fclose(f);
    }
    if (s.empty()) {
        struct utsname u;
        if (uname(&u) == 0) s = clean(u.sysname);
    }
    return "Linux" + (s.empty() ? std::string() : "; " + s);
#endif
}


void at_exit(void)
{
    if (!s_client) return;
    /* unlocks still being sent: a moment for them (rc_client keeps nothing on disk) */
    auto t0 = std::chrono::steady_clock::now();
    while (http_in_flight() > 0 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3))
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    fprintf(stderr, ACH_LOG_TAG " counters %s\n", achievements_counters_json().c_str());
    fflush(stderr);
}

void read_fake(void)
{
    const char *fake = env(ACH_ENV("RA_FAKE"));
    s_fake = fake && *fake;
    if (s_fake) s_fake_dir = fake;
}

}  // namespace

/* ---- the game's side ---------------------------------------------------------------------------- */

std::string program_version(void)
{
    static std::string v = [] {
#ifdef __ANDROID__
        std::string a = android_version();   /* the app's own (build.gradle) */
        return a.find("dev") != std::string::npos ? std::string() : a;
#endif
        FILE *f = fopen((options_exe_dir() + "/build.txt").c_str(), "r");
        if (!f) return std::string();
        char line[256] = "";
        if (!fgets(line, sizeof line, f)) line[0] = 0;
        fclose(f);
        std::string b = clean(line), w = b.substr(0, b.find(' '));
        if (w == "dev") return std::string();
        if (!w.empty() && (w[0] == 'v' || w[0] == 'V')) w = w.substr(1);
        return w;
    }();
    return v;
}

void achievements_rom(const uint8_t *rom, size_t n)
{
    md5_state_t st;
    md5_byte_t d[16];
    md5_init(&st);
    md5_append(&st, rom, (int)n);
    md5_finish(&st, d);
    char hex[33];
    for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
    s_hash = hex;
}

std::string achievements_user_agent(void)
{
    char clause[64] = "";
    if (rc_client_t *c = rc_client_create(read_memory, server_call_now)) {
        rc_client_get_user_agent_clause(c, clause, sizeof clause);
        rc_client_destroy(c);
    }
    std::string ua = std::string(ACH_AGENT_NAME) + "/" + (program_version().empty() ? std::string("dev") : program_version()) + " (" + os_for_agent() + ")";
    if (clause[0]) ua += std::string(" ") + clause;
    for (char &ch : ua)
        if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7E) ch = '?';
    return ua;
}

void achievements_init(bool played)
{
    read_fake();
    s_played = played;
    if (!played && !s_fake) return;   /* headless runs: never */
    if (!achievements_enabled_ini()) return;
    std::string user = options_ini_get("achievements", "user", ""), token = options_ini_get("achievements", "token", "");
    if (s_fake && user.empty()) {   /* the test server's sign-in for runs that have no settings file (netplay's seats) */
        if (const char *u = env(ACH_ENV("RA_USER"))) user = u;
        if (const char *t = env(ACH_ENV("RA_TOKEN"))) token = t;
    }
    if (user.empty() || token.empty()) return;
    std::string why;
    if (!s_fake && !http_available(&why)) {
        s_stage = "no https";
        say("ACHIEVEMENTS ARE OFF", why.c_str());
        return;
    }
    if (s_hash.empty()) return;
    s_ua = achievements_user_agent();
    s_client = new_client(server_call);
    if (!s_client) return;
    rc_client_set_event_handler(s_client, on_event);
    fprintf(stderr, ACH_LOG_TAG " casual mode, ROM %s, as %s\n", s_hash.c_str(), s_ua.c_str());
    s_stage = "signing in";
    rc_client_begin_login_with_token(s_client, user.c_str(), token.c_str(), on_login, nullptr);
    atexit(at_exit);
}

bool achievements_on(void) { return s_client != nullptr; }

void achievements_frame(uint64_t frame)
{
    if (!s_client) return;
    s_frame = frame;
    s_ram_valid = false;   /* this frame's RAM, exported at the first read */
    pump();
    if (rc_client_is_game_loaded(s_client)) {
        rc_client_do_frame(s_client);
        c_frames++;
    } else
        rc_client_idle(s_client);
}

void achievements_progress(std::vector<uint8_t> &out)
{
    out.clear();
    if (!s_client || !rc_client_is_game_loaded(s_client)) return;
    size_t n = rc_client_progress_size(s_client);
    out.resize(n);
    if (rc_client_serialize_progress_sized(s_client, out.data(), n) != RC_OK) out.clear();
}

void achievements_restore(const std::vector<uint8_t> &in)
{
    if (!s_client || !rc_client_is_game_loaded(s_client)) return;
    s_ram_valid = false;
    static const char *skip = env(ACH_ENV("RA_SKIP_RESTORE"));   /* achievecheck.py's negative control */
    if (skip && *skip && strcmp(skip, "0")) return;
    if (in.empty()) rc_client_reset(s_client);   /* a state from before the set loaded: from the start */
    else rc_client_deserialize_progress_sized(s_client, in.data(), in.size());
}

std::string achievements_counters_json(void)
{
    char b[512];
    snprintf(b, sizeof b,
             "{\"stage\": \"%s\", \"hardcore\": %d, \"frames\": %llu, \"reads\": %llu, \"requests\": %llu, \"failed\": %llu, "
             "\"unlocks\": %llu, \"badges\": {\"fetched\": %d, \"cached\": %d, \"failed\": %d, \"shown\": %d}}",
             s_stage, s_client ? rc_client_get_hardcore_enabled(s_client) : 0, (unsigned long long)c_frames,
             (unsigned long long)c_reads, (unsigned long long)c_requests, (unsigned long long)c_failed,
             (unsigned long long)c_unlocks, c_badges_fetched.load(), c_badges_cached.load(), c_badges_failed.load(),
             c_badges_shown);
    return b;
}

int achievements_http_selftest(const char *url)
{
    std::string why;
    if (!http_available(&why)) {
        fprintf(stderr, ACH_LOG_TAG " http selftest: no HTTPS: %s\n", why.c_str());
        return 1;
    }
    std::string ua = achievements_user_agent();
    HttpResult r = http_request(url, "", "", ua);
    fprintf(stderr, ACH_LOG_TAG " http selftest: %s -> status %d, %zu bytes%s%s (as %s)\n", url, r.status, r.body.size(),
            r.error.empty() ? "" : ", ", r.error.c_str(), ua.c_str());
    return r.status >= 200 && r.status < 400 ? 0 : 1;
}

/* ---- the launcher's side ------------------------------------------------------------------------ */

struct SignIn {
    bool done = false;
    int result = 0;
    std::string error;
};

static void RC_CCONV on_sign_in(int result, const char *error, rc_client_t *, void *data)
{
    SignIn *s = (SignIn *)data;
    s->done = true;
    s->result = result;
    s->error = error ? error : rc_error_str(result);
}

bool achievements_sign_in(const std::string &user, const std::string &password, AchSignIn *out)
{
    read_fake();
    std::string why;
    if (!s_fake && !http_available(&why)) { out->error = why; return false; }
    if (s_ua.empty()) s_ua = achievements_user_agent();
    rc_client_t *c = new_client(server_call_now);
    if (!c) { out->error = "rc_client_create failed"; return false; }
    SignIn s;
    rc_client_begin_login_with_password(c, user.c_str(), password.c_str(), on_sign_in, &s);
    bool ok = s.done && s.result == RC_OK;
    if (!s.done) out->error = "no answer";
    else if (!ok) out->error = s.error;
    else {
        const rc_client_user_t *u = rc_client_get_user_info(c);
        ok = u && u->token && *u->token;
        if (!ok) out->error = "RetroAchievements gave no token";
        else {
            out->user = u->username && *u->username ? u->username : user;
            out->display_name = u->display_name && *u->display_name ? u->display_name : out->user;
            out->token = u->token;
        }
    }
    rc_client_destroy(c);
    return ok;
}

bool achievements_remember(const AchSignIn &in)
{
    return options_ini_write("achievements", {{"enabled", "1"}, {"user", in.user}, {"token", in.token}}, ini_comment());
}

void achievements_sign_out(void)
{
    options_ini_write("achievements", {{"enabled", achievements_enabled_ini() ? "1" : "0"}}, ini_comment());
}

std::string achievements_signed_in_user(void)
{
    if (options_ini_get("achievements", "token", "").empty()) return std::string();
    return options_ini_get("achievements", "user", "");
}

bool achievements_enabled_ini(void) { return options_ini_get("achievements", "enabled", "1") != "0"; }

void achievements_set_enabled_ini(bool on)
{
    std::string user = options_ini_get("achievements", "user", ""), token = options_ini_get("achievements", "token", "");
    std::vector<std::pair<std::string, std::string>> kv = {{"enabled", on ? "1" : "0"}};
    if (!token.empty()) {
        kv.push_back({"user", user});
        kv.push_back({"token", token});
    }
    options_ini_write("achievements", kv, ini_comment());
}
