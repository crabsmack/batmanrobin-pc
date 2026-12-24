/* netplay.cpp - the native runner's rollback netplay (phase 7: docs/phases/P7-online.md R1-R5, O2-O5):
 * the engine's libraries (recomp-net: sessions, transports, the rollback episode driver; rbengine: the
 * tick-keyed snapshot ring) with this runner's own host table. Adapted from the X-Men 2 port's
 * platform/native/netplay.cpp (the same kit), cut to two seats.
 *
 *   batmanrobin_native ROM --netplay lan|ice --seat I [--seats 2] --bind HOST:PORT [--peer HOST:PORT]
 *       [--input-delay D] [--netplay-json F] [--ice-signal-dir DIR] [--benchmark FRAMES]
 *   batmanrobin_native --netplay --json     the transports and seats this build has, then exit 0
 *
 * A tick is a host frame of the session machine (nm_set_play(1): an extra V-int of a sync interval is
 * a frame of its own, as a played run shows it); tick t is host frame t+1 and the snapshot keyed t is
 * the state before it (key 0 right after power-on). Seat i plays pad i+1. Seat 0 hosts: its game
 * options (R3: lives, weapon_level, start_stage, weapon_loss, whether 16:9-gameplay is on) and the controller types
 * are sealed into the session before tick 0 (a pre-match transfer, then checked by the driver's mod-set
 * handshake: a seat with another set refuses the match); each seat keeps its own picture and sound
 * options (the canonical digest leaves the picture's state out: runner.cpp main_np_digest).
 *
 * A replay (INLINE: inside poll_admit) is quiet: the ticks run, rows and digests are rewritten (a seat's
 * sync rows and digest.csv are its final timeline, written when the session ends), nothing is shown or
 * heard. With --benchmark FRAMES (the harness, tools/netplay.py: headless, paced at the NTSC rate) the
 * seat plays its script's column until every seat has agreed on the digests through FRAMES, drains the
 * match (rnet_rb_driver_request_quiesce) and exits 0.
 */
#include <chrono>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>

#ifdef __ANDROID__
#include "android_host.h"
#endif
#include "achievements.h"
#include "host_sdl.h"
#include "native_machine.h"
#include "netplay.h"
#include "options.h"
#include "state.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#endif

extern "C" {
#include "recomp_net/config.h"
#include "recomp_net/ice.h"
#include "recomp_net/rb_driver.h"
#include "recomp_net/session.h"
#include "retcomm_rbengine/mono_ms.h"
#include "retcomm_rbengine/snap_ring.h"
}

#define NP_PAD_MASK 0x0FFFu
#define NP_PERIOD_US 16688.9   /* NTSC: 262 lines of 3420 master clocks at 53.693175 MHz */
/* The netplay version (R5): every release whose game differs bumps it, so seats of different games
   refuse each other at the seal instead of desyncing. 1: the first (v1.2, phase 7). 2: the weapon_loss
   option (R41) among the sealed ones (a seat of 1 would not take it). 3: R43 (the gameplay mode plays
   4:3 in the Freeze arena and the Hatter road: a v1.3 seat sealed to 16:9-gameplay plays those arenas
   differently) and R42's defaults (v1.4). 4: the game-over snow's side flakes placed for the wide edge in
   the gameplay mode (v1.5, playtest 2026-12-16). 5: recomp-net with upstream's 66 commits merged (v1.6: its
   wire and rollback exchange changed; the seal's identity is this version only). 6: views from 16:10 to
   20:9, the sealed `gameplay` their px per side. */
#define NP_VERSION "batmanrobin-native-netplay-6"

/* The input delay D is 5 ticks (83 ms), the rollback driver's own floor (X-Men 2's measured choice):
   the scheduler's auto-delay is off unless RBE_RB_AUTO_DELAY says otherwise, so a link slower than the
   cushion is predicted and rolled back, not added to every player's input lag. */
static struct {
    bool on;
    std::string transport = "lan", bind, peer, json_path, sig_dir;
    int seat = 0, seats = 2, delay = 5;
    uint32_t session_id = 0x42524E31u;   /* "BRN1" */
} N;

static RNetSession *s_session;
static RNetRbDriver *s_drv;
static RbeSnapRing *s_ring;
static uint16_t s_rows[2];
static int s_local_slot, s_slot_count;
static int s_input_delay, s_input_prediction;
static uint32_t s_replays, s_replay_ticks, s_max_replay, s_cur_replay;
static uint64_t s_late, s_frames;
static std::string s_seal;   /* the sealed configuration (the mod set's text) */
static double s_replay_us, s_replay_us_max, s_save_us, s_saves;
static bool s_played;        /* a played session (netplay_run(0)): a person, maybe with no console, is told */
static bool s_in_replay;

static double now_us(void)
{
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

/* a played session's failure, for a player (a message box: started from the launcher there is no
   console to read) */
static void np_tell(const std::string &what)
{
    if (!s_played) return;
    std::string m;
    if (what.find("refus") != std::string::npos || what.find("can't be taken") != std::string::npos)
        m = "The other game refused the match (" + what + ").\n\nBoth players need the same version of the game.";
    else m = "Online play stopped: " + what;
    host_message(m.c_str());
}

[[noreturn]] static void np_fail(const char *what)
{
    fprintf(stderr, "[netplay] %s\n", what);
    fflush(stderr);
    np_tell(what);
    exit(6);
}

bool netplay_enabled(void) { return N.on; }
const char *netplay_version(void) { return NP_VERSION; }

void netplay_print_json(void)
{
#if defined(RNET_ENABLE_ICE)
    printf("{\"transports\": [\"lan\", \"ice\"], \"max_seats\": 2, \"version\": \"%s\"}\n", NP_VERSION);
#else
    printf("{\"transports\": [\"lan\"], \"max_seats\": 2, \"version\": \"%s\"}\n", NP_VERSION);
#endif
    fflush(stdout);
}

bool netplay_arg(int argc, char **argv, int *i)
{
    const char *a = argv[*i];
    auto val = [&](void) -> const char * {
        if (*i + 1 >= argc) { fprintf(stderr, "[netplay] %s needs a value\n", a); exit(2); }
        return argv[++*i];
    };
    if (!strcmp(a, "--netplay")) {
        std::string t = val();
        if (t == "--json") { netplay_print_json(); exit(0); }
        if (t != "lan" && t != "ice") { fprintf(stderr, "[netplay] unknown transport %s\n", t.c_str()); exit(2); }
        N.on = true;
        N.transport = t;
    } else if (!strcmp(a, "--seat")) N.seat = atoi(val());
    else if (!strcmp(a, "--seats")) N.seats = atoi(val());
    else if (!strcmp(a, "--bind")) N.bind = val();
    else if (!strcmp(a, "--peer")) N.peer = val();
    else if (!strcmp(a, "--input-delay")) N.delay = atoi(val());
    else if (!strcmp(a, "--netplay-json")) N.json_path = val();
    else if (!strcmp(a, "--ice-signal-dir")) N.sig_dir = val();
    else return false;
    return true;
}

/* ---- the seal (R3): the host's game options and controller types ----------------------------------- */

/* the version the seal carries; BR_NP_VERSION stands in for another build's (O3's refusal test: a seat
   of another game must refuse the match, not desync) */
static const char *seal_version(void)
{
    const char *v = getenv("BR_NP_VERSION");
    return v && *v ? v : NP_VERSION;
}

static std::string seal_text(void)
{
    char b[48];
    snprintf(b, sizeof b, ";pads=%d,%d", main_pad_type(0), main_pad_type(1));
    return std::string(seal_version()) + ";" + options_game_text() + b;
}

static bool seal_adopt(const std::string &t)
{
    size_t a = t.find(';'), b = t.find(";pads=");
    if (a == std::string::npos || b == std::string::npos || b < a || t.substr(0, a) != seal_version()) return false;
    int p1, p2;
    if (sscanf(t.c_str() + b + 6, "%d,%d", &p1, &p2) != 2 || p1 < 0 || p1 > 2 || p2 < 0 || p2 > 2) return false;
    if (!options_adopt_game(t.substr(a + 1, b - a - 1))) return false;
    main_set_pad_types(p1, p2);
    return true;
}

/* a joiner is told what it plays with that the host chose (the user, 2026-12-23: a host's wide view on a screen of
   another shape has black bars, and it should be clear why). The box starts its time at the first picture, which
   is 4:3: a line fits its 38 letters, so the view, the stage and the rest have one each */
static void shared_notice(void)
{
    std::string l[3];
    for (std::string s : options_shared(true)) {
        for (char &c : s) c = (char)toupper((unsigned char)c);
        std::string &to = l[s.find(" WIDE ") != std::string::npos ? 0 : !s.compare(0, 6, "START ") ? 1 : 2];
        to += (to.empty() ? "" : ", ") + s;
    }
    const char *lines[4] = { "THE HOST'S SETTINGS, FOR BOTH PLAYERS:" };
    int n = 1;
    for (const std::string &s : l) if (!s.empty()) lines[n++] = s.c_str();
    if (n == 1) return;   /* the cartridge's game: each seat's own view */
    for (int i = 1; i < n; i++) fprintf(stderr, "[netplay] the host's settings, shown: %s\n", lines[i]);
    host_notice(lines, n, 8000);
}

static int modset_check(const char *want, char *reason, uint32_t cap)
{
    if (want && s_seal == want) return 0;
    snprintf(reason, cap, "the session's configuration differs from the host's");
    return 1;
}

static uint32_t fnv32(const std::string &s)
{
    uint32_t h = 2166136261u;
    for (unsigned char ch : s) h = (h ^ ch) * 16777619u;
    return h;
}

/* ---- the session's host table (the driver publishes) ---------------------------------------------- */

static void encode(uint16_t buttons, RNetInputSample *out, rnet_u32 tick)
{
    memset(out, 0, sizeof *out);
    out->tick = tick;
    out->size = 4;
    out->bytes[0] = (rnet_u8)(buttons & 0xFF);
    out->bytes[1] = (rnet_u8)(buttons >> 8 & 0x0F);
    out->valid = 1;
}

/* The seat's own pad: sampled at sim tick t, it is played at tick t+D (the session's input delay; ticks
   0..D-1 play neutral pads), so a script's column is read at that tick's host frame, t+D+1; a played
   seat's pad is the device's now. */
static void sample_local(rnet_u32 tick, RNetInputSample *out, void *ctx)
{
    (void)ctx;
    uint64_t d = s_session ? rnet_session_committed_delay(s_session) : (uint64_t)N.delay;
    encode(main_local_pad((uint64_t)tick + d + 1, N.seat), out, tick);
}

static void session_publish(rnet_u32, const RNetInputSample *, int, void *) {}

/* ---- ICE signalling without a lobby (R2: no server): files in --ice-signal-dir, seat i writing
   sig<i>.txt and reading its peer's; one signal a line, "type flag text" ------------------------------ */

static FILE *s_sig_out;
static long s_sig_in_at;

static void ice_on_signal(const RNetSignal *msg, void *ctx)
{
    (void)ctx;
    if (!s_sig_out || !msg) return;
    std::string t;   /* an SDP is several lines: they travel as \n, a backslash as \\ */
    for (const char *p = msg->text; *p; p++) {
        if (*p == '\n') t += "\\n";
        else if (*p == '\\') t += "\\\\";
        else if (*p != '\r') t += *p;
    }
    fprintf(s_sig_out, "%d %u %s\n", (int)msg->type, (unsigned)msg->flag, t.c_str());
    fflush(s_sig_out);
}

static void ice_pump_signals(void)
{
    if (N.transport != "ice" || !s_session) return;
    std::string path = N.sig_dir + "/sig" + std::to_string(1 - N.seat) + ".txt";
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return;
    if (fseek(f, s_sig_in_at, SEEK_SET) == 0) {
        char line[2200];
        while (fgets(line, sizeof line, f)) {
            size_t n = strlen(line);
            if (!n || line[n - 1] != '\n') break;   /* a line still being written: next time */
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            char *a = strchr(line, ' '), *b = a ? strchr(a + 1, ' ') : nullptr;
            if (!b) continue;
            *a = *b = 0;
            RNetSignal sig;
            memset(&sig, 0, sizeof sig);
            int type = atoi(line);   /* the peer's own (local) SDP and candidates are our remote ones */
            if (type == RNET_SIGNAL_LOCAL_SDP) type = RNET_SIGNAL_REMOTE_SDP;
            else if (type == RNET_SIGNAL_LOCAL_CANDIDATE) type = RNET_SIGNAL_REMOTE_CANDIDATE;
            sig.type = (RNetSignalType)type;
            sig.flag = (rnet_u8)strtoul(a + 1, nullptr, 10);
            sig.peer_slot = 0xFF;
            std::string t;
            for (const char *p = b + 1; *p; p++) {
                if (*p == '\\' && p[1] == 'n') { t += '\n'; p++; }
                else if (*p == '\\' && p[1] == '\\') { t += '\\'; p++; }
                else t += *p;
            }
            snprintf(sig.text, sizeof sig.text, "%s", t.c_str());
            rnet_session_push_signal(s_session, &sig);
            s_sig_in_at = ftell(f);
        }
    }
    fclose(f);
}

/* ---- the rollback host table ----------------------------------------------------------------------- */

static int ring_serialize(void *ctx, uint32_t tick, uint8_t **out, size_t *len)
{
    (void)ctx;
    static Snapshot snap;
    static std::vector<uint8_t> blob;
    main_np_log_mark(tick);   /* where the session's input log stood at this tick */
    state_save(snap);
    state_serialize(snap, blob);
    uint8_t *p = (uint8_t *)malloc(blob.size());
    if (!p) return 0;
    memcpy(p, blob.data(), blob.size());
    *out = p;
    *len = blob.size();
    return 1;
}

static int ring_deserialize(void *ctx, uint32_t tick, const uint8_t *data, size_t len)
{
    (void)ctx;
    static Snapshot snap;
    /* R7's negative control (tools/p7_online.py O3): a rollback that doesn't restore the game must fail */
    static const bool noload = getenv("BR_NP_SELFTEST_NOLOAD") != nullptr;
    if (!state_deserialize(data, len, snap)) return 0;
    if (!noload) state_load(snap, nullptr);
    main_np_log_back(tick);
    return 1;
}

static const RbeSnapVTable s_snap_vt = { nullptr, ring_serialize, ring_deserialize };

static int h_snap_save(void *c, uint32_t t)
{
    (void)c;
    double t0 = now_us();
    int ok = rbe_snap_ring_save(s_ring, t, &s_snap_vt);
    s_save_us += now_us() - t0;
    s_saves++;
    return ok;
}
static int h_snap_load(void *c, uint32_t t) { (void)c; return rbe_snap_ring_load(s_ring, t, &s_snap_vt); }
static int h_snap_has(void *c, uint32_t t) { (void)c; return rbe_snap_ring_has(s_ring, t); }
static int h_snap_oldest(void *c, uint32_t *o)
{
    (void)c;
    if (rbe_snap_ring_count(s_ring) == 0) return 0;
    *o = rbe_snap_ring_oldest_tick(s_ring);
    return 1;
}
static void h_snap_drop_after(void *c, uint32_t t) { (void)c; (void)rbe_snap_ring_drop_after(s_ring, t); }

static void h_publish(void *ctx, uint32_t tick, const RNetRbFrame *rows, int slots, int replay)
{
    (void)ctx; (void)tick; (void)replay;
    memset(s_rows, 0, sizeof s_rows);
    for (int i = 0; i < slots && i < 2; i++) s_rows[i] = (uint16_t)(rows[i].buttons & NP_PAD_MASK);
}

/* RetroAchievements (achievements.cpp): a run of `tick`, live or replayed, begins with these pads; what an
   earlier run of it kept for the conditions goes */
static void ach_tick(uint32_t tick)
{
    const uint16_t rows[4] = { s_rows[0], s_rows[1], 0, 0 };   /* the client takes four seats */
    achievements_net_tick(tick, rows);
}

static int h_run_tick(void *ctx, uint32_t tick)
{
    (void)ctx;
    ach_tick(tick);
    double t0 = now_us();
    main_np_tick(s_rows, 1);
    double us = now_us() - t0;
    s_replay_us += us;
    if (us > s_replay_us_max) s_replay_us_max = us;
    s_replay_ticks++;
    s_cur_replay++;
    return 1;
}

static void h_resim_begin(void *ctx)
{
    (void)ctx;
    s_in_replay = true;
    s_cur_replay = 0;
    nm_set_render(0);
}

static void h_resim_end(void *ctx)
{
    (void)ctx;
    s_in_replay = false;
    nm_set_render(1);
    s_replays++;
    if (s_cur_replay > s_max_replay) s_max_replay = s_cur_replay;
}

static uint32_t fold32(uint64_t v) { return (uint32_t)(v ^ v >> 32); }

static uint32_t h_digest_master(void *ctx) { (void)ctx; return fold32(main_np_digest(nullptr)); }

static void h_digest_parts(void *ctx, RNetRbDigestParts *out)
{
    (void)ctx;
    uint64_t p[3];
    out->master = fold32(main_np_digest(p));
    for (int i = 0; i < 3; i++) out->part[i] = fold32(p[i]);
}

static void h_decode(void *ctx, int slot, const RNetInputSample *in, RNetRbFrame *out)
{
    (void)ctx; (void)slot;
    out->buttons = (uint16_t)((in->bytes[0] | (uint16_t)in->bytes[1] << 8) & NP_PAD_MASK);
    out->stick_x = out->stick_y = 0;
    out->analog = 0;
}

static void h_sanitize(void *ctx, int slot, RNetRbFrame *f)
{
    (void)ctx; (void)slot;
    f->buttons &= NP_PAD_MASK;
    f->stick_x = f->stick_y = 0;
    f->analog = 0;
}

static void h_neutral(void *ctx, int slot, RNetRbFrame *out) { (void)ctx; (void)slot; out->buttons = 0; }

static void h_boot_digest_noted(void *ctx)
{
    (void)ctx;
    uint64_t p[3];
    uint64_t m = main_np_digest(p);
    fprintf(stderr, "[netplay] boot digest %016llx (game %08llx z80 %08llx sync %llu)\n", (unsigned long long)m,
            (unsigned long long)p[0], (unsigned long long)p[1], (unsigned long long)p[2]);
}

static void h_return_to_lobby(void *ctx)
{
    (void)ctx;
    const char *why = s_drv ? rnet_rb_driver_refusal(s_drv) : nullptr;
    fprintf(stderr, "[netplay] the match was refused: %s\n", why ? why : "?");
    fflush(stderr);
    np_tell(std::string("refused: ") + (why ? why : "?"));
    exit(7);
}

static uint32_t h_now_ms(void *ctx) { (void)ctx; return rbe_mono_ms(); }

/* ---- before the match: the waiting screen and the seal's transfer ----------------------------------- */

#ifdef __ANDROID__
#define STOP_HOW "BACK TO STOP"
#else
#define STOP_HOW "ESC OR CLOSE THE WINDOW TO STOP"
#endif

static void wait_screen(double secs)
{
    char l2[48], l3[48];
    size_t colon = N.bind.rfind(':');
    std::string port = colon == std::string::npos ? N.bind : N.bind.substr(colon + 1);
    if (N.transport == "ice") snprintf(l2, sizeof l2, "CONNECTING THROUGH THE ROUTERS");
    else if (N.seat == 0) snprintf(l2, sizeof l2, "HOSTING ON PORT %s", port.c_str());
    else snprintf(l2, sizeof l2, "JOINING %.30s", N.peer.c_str());
    int s = (int)secs;
    snprintf(l3, sizeof l3, "%d:%02d", s / 60, s % 60);
    const char *lines[] = { N.seat == 0 ? "WAITING FOR PLAYER 2" : "WAITING FOR THE HOST", "", l2, l3, "",
                            STOP_HOW };
    host_wait_screen(lines, 6);
}

/* the pre-match transfer of the seal: the host sends it, the guest adopts it (nobody runs tick 0 before
   it has landed) */
static void seal_exchange(void)
{
    bool sent = false;
    double t0 = now_us(), drawn = 0;
    for (;;) {
        ice_pump_signals();
        rnet_session_pump(s_session);
        if (rnet_session_is_running(s_session)) {
            if (N.seat == 0 && !sent) {
                if (rnet_session_state_begin(s_session, RNET_STATE_OP_SRAM, 0, s_seal.data(), s_seal.size() + 1) != 0)
                    np_fail("cannot send the session's configuration");
                sent = true;
            }
            rnet_u8 op = 0, slot = 0;
            const void *data = nullptr;
            size_t size = 0;
            if (rnet_session_state_take_ready(s_session, &op, &slot, &data, &size)) {
                if (op == RNET_STATE_OP_SRAM && N.seat != 0) {
                    std::string t((const char *)data, size ? size - 1 : 0);
                    if (!seal_adopt(t)) {
                        fprintf(stderr, "[netplay] the host's configuration can't be taken: %s\n", t.c_str());
                        np_fail("refusing the match: the host has another version of the game");
                    }
                    s_seal = seal_text();
                }
                rnet_session_state_finish(s_session, 0);
                if (op == RNET_STATE_OP_SRAM) return;
            }
        }
        /* A played session waits as long as it takes (X-Men 2, the user 2026-11-18: "why are we killing
           the online play if nobody connects in 60 seconds? seems excessive"), on a screen saying so; Esc
           or closing the window ends it. The harness's seats (started together) give up after 60 s. */
        if (!s_played && now_us() - t0 > 60e6) np_fail("no session after 60 s (the other seat never came)");
        if (s_played && now_us() - drawn >= 33e3) {
            drawn = now_us();
            wait_screen((drawn - t0) / 1e6);
        }
        (void)rnet_session_wait_recv(s_session, 2);
    }
}

static void write_json(void)
{
    if (N.json_path.empty()) return;
    FILE *f = fopen(N.json_path.c_str(), "w");
    if (!f) return;
    fprintf(f, "{\"seat\": %d, \"options\": %s, \"rollbacks\": %u, \"max_rollback\": %u, \"replayed_ticks\": %u, "
               "\"late_frames\": %llu, \"frames\": %llu, \"episodes\": %u, \"desyncs\": %u, \"rtt_ms\": %u, "
               "\"replay_tick_us\": %.0f, \"replay_tick_us_max\": %.0f, \"snapshot_save_us\": %.0f, "
               "\"transport\": \"%s\", \"seal\": \"%s\", \"sections\": %s}\n",
            N.seat, options_effective_json().c_str(), s_replays, s_max_replay, s_replay_ticks,
            (unsigned long long)s_late, (unsigned long long)s_frames,
            s_drv ? rnet_rb_driver_episode_count(s_drv) : 0, s_drv ? rnet_rb_driver_desync_count(s_drv) : 0,
            s_drv ? rnet_rb_driver_rtt_estimate_ms(s_drv) : 0,
            s_replay_ticks ? s_replay_us / s_replay_ticks : 0.0, s_replay_us_max, s_saves ? s_save_us / s_saves : 0.0,
            N.transport.c_str(), s_seal.c_str(), state_sections_json().c_str());
    fclose(f);
}

static void start_transport(void)
{
    int rc;
    if (N.transport == "lan")
        rc = rnet_session_start_lan(s_session, N.bind.c_str(), N.peer.empty() ? nullptr : N.peer.c_str());
    else {
#if defined(RNET_ENABLE_ICE)
        if (N.sig_dir.empty()) np_fail("ice: --ice-signal-dir DIR");
        RNetIceConfig ice;
        rnet_ice_config_init_defaults(&ice);   /* a public STUN server (R2) */
        ice.controlling = (rnet_u8)(N.seat == 0);
        rc = rnet_session_start_ice(s_session, &ice);
#else
        rc = -1;
#endif
    }
    if (rc != 0) np_fail("the transport didn't start");
}

/* ---- the loop ---------------------------------------------------------------------------------------- */

static void np_bye(void)
{
    if (s_session) (void)rnet_session_send_bye(s_session);
}

/* at exit: what the session confirmed by then goes to the conditions (its unlocks are sent by
   achievements.cpp's own exit hook, registered earlier, so run after this one); never the ticks past it */
static void np_ach_end(void)
{
    if (s_drv) achievements_net_confirmed(rnet_rb_driver_confirmed_through(s_drv) + 1);
    achievements_net_end();
}

void netplay_run(uint64_t frames)
{
    s_played = frames == 0;
#ifdef __ANDROID__
    if (s_played) android_low_latency_wifi(true);   /* Wi-Fi's power saving holds packets back 100 ms and more */
#endif
    if (N.seats != 2 || N.seat < 0 || N.seat >= N.seats) np_fail("--seat 0 or 1 (two seats)");
    if (N.transport != "ice" && (N.bind.empty() || (N.seat && N.peer.empty())))
        np_fail("--bind HOST:PORT (and --peer HOST:PORT for the guest)");
    nm_state_init();   /* the snapshot sections (machine.cpp) */

    RNetConfig rc;
    rnet_config_init_defaults(&rc);
    rc.slot_count = (rnet_u8)N.seats;
    rc.local_slot = (rnet_u8)N.seat;
    rc.input_delay = (rnet_u8)N.delay;
    rc.session_id = N.session_id;
    RNetHostVTable vt;
    memset(&vt, 0, sizeof vt);
    vt.sample_local = sample_local;
    vt.publish = session_publish;
    if (N.transport == "ice") {
        std::string p = N.sig_dir + "/sig" + std::to_string(N.seat) + ".txt";
        if (!(s_sig_out = fopen(p.c_str(), "ab"))) np_fail("cannot write the ICE signals");
        vt.on_signal = ice_on_signal;
    }
    s_session = rnet_session_create(&rc, &vt);
    if (!s_session) np_fail("cannot make the session");
    start_transport();
    if (s_played) atexit(np_bye);   /* the window closed (host_quit's exit): the other seat is told at once */
    s_local_slot = N.seat;
    s_slot_count = N.seats;
    s_input_delay = N.delay;
    if (N.seat == 0) options_online(g_opt.widescreen_gameplay ? g_opt.ws_margin : 0);   /* the host's own, sealed as they are */
    s_seal = seal_text();
    seal_exchange();
    fprintf(stderr, "[netplay] seat %d of %d (%s), sealed: %s\n", N.seat, N.seats, N.transport.c_str(), s_seal.c_str());
    if (s_played && N.seat) shared_notice();

    if (!getenv("RBE_RB_AUTO_DELAY")) {
        static char off[] = "RBE_RB_AUTO_DELAY=0";
        putenv(off);
    }
    s_drv = rnet_rb_driver_create();
    rnet_rb_driver_set_identity(s_drv, fnv32(seal_version()), fnv32(s_seal));
    rnet_rb_driver_set_modset(s_drv, s_seal.c_str(), modset_check, nullptr);
    s_ring = rbe_snap_ring_create(64);
    RNetRbDriverConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.session = &s_session;
    cfg.local_slot = &s_local_slot;
    cfg.slot_count = &s_slot_count;
    cfg.input_delay = &s_input_delay;
    cfg.input_prediction = &s_input_prediction;
    cfg.replay_mode = RNET_RB_REPLAY_INLINE;
    cfg.part_names[0] = "game";
    cfg.part_names[1] = "z80";
    cfg.part_names[2] = "sync";
    cfg.snap_depth = 64;
    cfg.log_prefix = "br_netplay";
    cfg.env_alias = "BR_RB";
    cfg.inject_flip_bits = 0x00F0u;   /* A, B, C, Start: what the game reads in play and in menus */
    RNetRbHost host;
    memset(&host, 0, sizeof host);
    host.snap_save = h_snap_save;
    host.snap_load = h_snap_load;
    host.snap_has = h_snap_has;
    host.snap_oldest = h_snap_oldest;
    host.snap_drop_after = h_snap_drop_after;
    host.publish = h_publish;
    host.run_tick = h_run_tick;
    host.resim_begin = h_resim_begin;
    host.resim_end = h_resim_end;
    host.digest_master = h_digest_master;
    host.digest_parts = h_digest_parts;
    host.decode_sample = h_decode;
    host.sanitize_row = h_sanitize;
    host.neutral_row = h_neutral;
    host.boot_digest_noted = h_boot_digest_noted;
    host.request_return_to_lobby = h_return_to_lobby;
    host.now_ms = h_now_ms;
    if (!rnet_rb_driver_start(s_drv, &cfg, &host)) np_fail("the rollback driver didn't start");
    achievements_net_begin();   /* signed in: the conditions on confirmed ticks only (achievements.cpp) */
    atexit(np_ach_end);

    /* Pacing (X-Men 2's, measured there: late frames 986 -> ~2): live frames on the NTSC clock. The
       harness's seat waits for a frame's time, then asks the scheduler for it; a played seat waits in its
       present instead. When the scheduler holds a frame (its timesync slows the seat that runs ahead; its
       grace waits for a remote input before inventing it), the clock moves by the hold, so the seat is
       slowed instead of making the hold up on the next frames. A frame shown more than a period after the
       one before (more than two periods between them) is late: a visible hitch. */
    const bool paced_here = !s_played;
#ifdef _WIN32
    timeBeginPeriod(1);   /* 1 ms waits (the default timer turns a 1 ms wait into 15.6 ms: a hitch) */
#endif
    double prev = 0, next = 0, held = 0;
    bool quiescing = false;
    for (;;) {
        ice_pump_signals();
        rnet_session_pump(s_session);
        double a0 = now_us();
        if (paced_here && next && a0 < next) {   /* not the frame's time yet */
            (void)rnet_session_wait_recv(s_session, next - a0 > 1500 ? 1 : 0);
            continue;
        }
        RNetRbAdmit a = rnet_rb_driver_poll_admit(s_drv);
        if (a == RNET_RB_ADMIT_LIVE) {
            double hold = held ? a0 - held : 0;
            held = 0;
            if (hold > 0 && next) {
                if (paced_here) next += hold;
                else main_np_slip(hold);
            }
            ach_tick(rnet_rb_driver_sim_tick(s_drv));   /* the live run of the tick */
            main_np_tick(s_rows, 0);
            rnet_rb_driver_finish_frame(s_drv);
            uint64_t tick = rnet_rb_driver_sim_tick(s_drv);
            double t = now_us();
            if (!next) next = t;
            next += NP_PERIOD_US;
            if (t > next + 4 * NP_PERIOD_US) next = t;   /* a long stall moves the clock */
            if (!frames || tick <= frames) {
                s_frames++;
                if (prev && t > prev + 2 * NP_PERIOD_US) s_late++;
            }
            prev = t;
        } else {
            if (!held) held = a0;
            (void)rnet_session_wait_recv(s_session, 1);
            /* played: a hold of more than a quarter second (the other player's game stalled, or the
               link) shows that it waits and keeps the window answering (Esc ends it) */
            if (s_played && now_us() - held > 250e3) {
                static double drawn;
                if (now_us() - drawn >= 33e3) {
                    drawn = now_us();
                    char l3[48];
                    int s = (int)((drawn - held) / 1e6);
                    snprintf(l3, sizeof l3, "%d:%02d", s / 60, s % 60);
                    const char *lines[] = { "WAITING FOR THE OTHER PLAYER", "", l3, "", STOP_HOW };
                    host_wait_screen(lines, 5);
                }
            }
        }
        /* the ticks every seat has confirmed (their digests agreed): their frames to the conditions */
        achievements_net_confirmed(rnet_rb_driver_confirmed_through(s_drv) + 1);
        /* played: the other player left (its window closed: a bye) or went silent for 10 s; the session ends
           with a message (the harness's seats drain together instead, below) */
        if (!frames && (rnet_session_peer_gone(s_session, 1 - N.seat) || rnet_session_peer_disconnected(s_session, 10000))) {
            fprintf(stderr, "[netplay] the other player left\n");
            fflush(stderr);
            host_message("The other player left the game, or the connection to them was lost.");
#ifdef __ANDROID__
            android_relaunch();   /* back to the launcher, as after any game there */
#endif
            exit(0);
        }
        if (!frames) continue;
        /* The end (the harness's sessions): the seat's rows through `frames` are final once it has run
           well past them on every seat's real inputs (the other seat's input tip past them, no correction
           open); then the match is drained and the seat leaves. */
        uint32_t sim = rnet_rb_driver_sim_tick(s_drv);
        if (!quiescing) {
            bool ready = sim >= frames + 60 && !rnet_rb_driver_episode_active(s_drv);
            for (int i = 0; ready && i < N.seats; i++) {
                rnet_u32 tip = 0;
                if (i != N.seat && (!rnet_session_remote_tip(s_session, i, &tip) || tip < frames + 30)) ready = false;
            }
            if (ready) {
                rnet_rb_driver_request_quiesce(s_drv);
                quiescing = true;
            }
        }
        RNetRbQuiesce q = rnet_rb_driver_quiesce_state(s_drv);
        if (q == RNET_RB_QUIESCE_DRAINED || q == RNET_RB_QUIESCE_TIMED_OUT) {
            if (sim < frames) {   /* drained by the peer before this seat got there: its rows are short */
                fprintf(stderr, "[netplay] drained at sim %u, before %llu\n", sim, (unsigned long long)frames);
                fflush(stderr);
                exit(8);
            }
            main_np_write_rows(frames);
            write_json();
            (void)rnet_session_send_bye(s_session);
            fprintf(stderr, "[netplay] done: %llu frames, %u replays (%u ticks, longest %u), %llu late; drain %s\n",
                    (unsigned long long)s_frames, s_replays, s_replay_ticks, s_max_replay, (unsigned long long)s_late,
                    q == RNET_RB_QUIESCE_DRAINED ? "complete" : "timed out");
            exit(0);
        }
    }
}
