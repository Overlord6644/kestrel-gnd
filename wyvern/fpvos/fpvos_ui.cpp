#define FPVOS_UI_BUILD
#include "wyvern/fpvos/fpvos_ui.h"
#include "wyvern/fpvos/air_settings.hpp"
#include "wyvern/fpvos/fpvos_menu.hpp"
#include "wyvern/instruments/ring_map.hpp"
#include "wyvern/fpvos/soft_canvas.hpp"

#include "base/settings.hpp"
#include "wyvern/instruments/instruments.hpp"
#include "lvgl.h"
#include "ui/controller.hpp"
#include "ui/canopy.hpp"
#include "ui/menu_rows.hpp"
#include "ui/hud_theme.hpp"
#include "ui/preferences.hpp"
#include "ui/record_on_arm.hpp"
#include "ui/trick_score.hpp"
#include "ui_lvgl/view.hpp"

#include "wyvern/telemetry/craft_view.h"
#include "wyvern/telemetry/messages.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

using namespace kestrel_ui;

static_assert(FUI_CAN_RECORD == fpvos_menu::kCanRecord && FUI_CAN_KEYFRAME == fpvos_menu::kCanKeyframe,
              "fpvos_ui.h and fpvos_menu.hpp name the same bits");

namespace {

std::string g_error;

// The picture LVGL draws the screens into: straight alpha.
struct Screen {
    std::vector<uint32_t> pixels = std::vector<uint32_t>((size_t)FUI_W * FUI_H);
    lv_display_t* display = nullptr;
    bool changed = false;
    Screen() {
        display = lv_display_create(FUI_W, FUI_H);
        lv_display_set_color_format(display, LV_COLOR_FORMAT_ARGB8888);
        lv_display_set_buffers(display, pixels.data(), nullptr, (uint32_t)(pixels.size() * 4), LV_DISPLAY_RENDER_MODE_DIRECT);
        lv_display_set_user_data(display, this);
        lv_display_set_flush_cb(display, [](lv_display_t* d, const lv_area_t*, uint8_t*) {
            static_cast<Screen*>(lv_display_get_user_data(d))->changed = true;
            lv_display_flush_ready(d);
        });
    }
    ~Screen() { lv_display_delete(display); }
};

struct Ui {
    Settings settings;
    Screen screen;
    Model model;
    Controller controller{model};
    std::unique_ptr<View> view;
    SoftCanvas instruments;
    std::unique_ptr<RingLayer> map;      // the ring map: kestrel-gnd's, as on the VRX
    float g_max = 0;                     // since the program started
    std::vector<uint32_t> out = std::vector<uint32_t>((size_t)FUI_W * FUI_H);
    uint64_t drawn_at = 0, lvgl_at = 0, instruments_at = 0;
    bool had_instruments = false;

    std::mutex lock;                     // the craft, from the network's thread
    craft_view craft;
    AirSettings air;
    mav_in in{};
    uint64_t heard = 0, shown = 0, now = 0;
    std::atomic<uint64_t> frames{0}, frame_at{0};
    uint64_t frames_seen = 0;
    int tricks_armed = -1;               // the arm state the tricks were last told
    std::shared_ptr<const std::vector<TrickLibraryMove>> trick_library;
    // fui_latency's: the goggles row's figure
    float lat_ms = -1;
    int lat_quality = 0;
    std::string lat_label;
    float peer_ms = -1;
    int peer_quality = 0, peer_fps = 0;
    uint64_t lat_at = 0;
    // The menu on this setup (fpvos_menu.hpp): what the program carries out
    // and knows, fpvOS's own HUD rows, the craft as the menu last saw it.
    fpvos_menu::Host host;
    fpvos_menu::Options options;
    craft_view menu_craft;
    FuiApply apply = nullptr;
    void* apply_ctx = nullptr;
    RecordOnArm on_arm;                  // DVR > Record on Arm, where the program records

    Ui(const std::string& assets) : instruments(FUI_W, FUI_H, assets + "/menu-fonts") {
        craft_view_init(&craft);
        craft_view_init(&menu_craft);
        view = std::make_unique<View>(controller, FUI_W, FUI_H, assets + "/1920x1080");
        const char* pack = getenv("FUI_MAP_PACK");                 // else pcpilot's own: <pcpilot>/maps
        map = std::make_unique<RingLayer>(pack && pack[0] ? pack : assets + "/../../maps/swisstopo.mbtiles");
    }
};
std::unique_ptr<Ui> g;

// One reading of a row: its value, what it is counted in, its warning.
// Every reading of the blades is written the same way (the value in the text
// colour, or the warning's; its unit after it, a step smaller and quiet):
//   a unit symbol against the value    "5" "mAh", "72" "°C SOC", "28" "ms"
//   a word after a count, spaced       "17" " SAT", "4" " MCS"
//   "--" for a value not known, its unit still said
struct Cell { std::string value, unit; int alert = 0; };

// The goggles row's latency: this screen's "24ms", amber when the clocks
// behind it are in doubt, "--ms" when there is none: never a guess. Then,
// when a PC shows this output and measures it too, its own after it ("141ms
// PC"): the HDMI and the webcam carry this one OSD, each viewer reads his.
std::vector<Cell> latency_cells(const Ui& u, bool pictures, uint64_t now) {
    const bool fresh = pictures && u.lat_at && now - u.lat_at <= 2000000;
    char b[32];
    std::vector<Cell> out;
    if (!fresh || u.lat_quality <= 0 || u.lat_ms <= 0) out.push_back({"--", "ms"});
    else {
        snprintf(b, sizeof(b), "%.0f", u.lat_ms);
        out.push_back({b, "ms", u.lat_quality == 1 ? 1 : 0});
    }
    if (fresh && u.peer_quality > 0 && u.peer_ms > 0) {
        snprintf(b, sizeof(b), "%.0f", u.peer_ms);
        const std::string who = u.lat_label.empty() ? std::string("PC") : u.lat_label;
        // its own rate too, a webcam's is not the camera's: one piece, the
        // row stays within the wire's 8 (hud_protocol.cpp)
        const std::string rate = u.peer_fps > 0 ? " " + std::to_string(u.peer_fps) + "fps" : "";
        out.push_back({b, "ms" + rate + " " + who, u.peer_quality == 1 ? 1 : 0});
    }
    return out;
}

std::string joined(const std::vector<std::string>& parts) {
    std::string s;
    for (const auto& p : parts) s += (s.empty() ? "" : " \xe2\x80\xa2 ") + p;
    return s;
}

// The canopies as the pilot asked: the left one the craft only, the right one
// the link and this receiver. Filled into fpvOS's own spots (ui/canopy_slots.hpp)
// after its layout: fpvOS draws and lines them up the same on every engine.
void panel_rows(Ui& u, HudData& d, uint64_t now) {
    craft_view v;
    {
        std::lock_guard<std::mutex> hold(u.lock);
        v = u.craft;
    }
    const int64_t t = (int64_t)now;
    char b[96];
    auto num = [&](const char* fmt, double x) { snprintf(b, sizeof(b), fmt, x); return std::string(b); };
    auto& left = d.panels[0].content;
    auto& right = d.panels[1].content;
    const bool air = view_fresh(v.air_at, t);
    const auto& video = u.model.backend.video;
    const bool pictures = video.stamp_us && now - video.stamp_us < 2000000;
    if (view_fresh(v.craft_at, t) && std::isfinite(v.g)) u.g_max = std::max(u.g_max, std::fabs(v.g));
    // A row: its icon, then its pieces with a bullet between them. Written as
    // fpvOS writes its own rows: the value first, its unit against it ("45C",
    // "25mW", "12ms"), a word after a count ("17 SAT"); "--" for the value
    // not known.
    auto row = [](canopy::RowIcon icon, std::vector<Cell> parts) {
        canopy::Row r;
        r.shown = true;
        r.icon = icon;
        for (size_t i = 0; i < parts.size(); i++) {
            if (i) {
                canopy::RowPart bullet;
                bullet.kind = canopy::RowPart::Kind::Bullet;
                bullet.text = "\xE2\x80\xA2";
                bullet.gap = 10;
                r.parts.push_back(bullet);
            }
            canopy::RowPart p;
            p.text = parts[i].value;
            p.unit = parts[i].unit;
            p.alert = parts[i].alert;
            p.gap = i ? 10 : 0;
            r.parts.push_back(p);
        }
        return r;
    };
    auto track = [](std::string label, std::string value, bool known, float level, int alert) {
        canopy::Track k;
        k.shown = true;
        k.label = std::move(label);
        k.value = std::move(value);
        k.level = known ? std::clamp(level, 0.0f, 1.0f) : 0;
        k.segments = canopy::kSegmentsMain;
        k.alert = alert;
        k.stale = !known;
        return k;
    };
    // left, the craft: fpvOS's pack figures (volts, amps) stay, the RC link
    // after them (the receiver's signal as the flight controller reports it,
    // amber under 40 %, red under 20 %); the tracks the pack (what is left,
    // or the cell) and its sag, each with its reading; the pack used and the
    // satellites, then the camera's own state
    const bool rc = view_fresh(v.rc_at, t) && v.rc_signal >= 0 && v.rc_signal <= 100;
    // Betaflight's RSSI on ExpressLRS is the receiver's uplink dBm laid over
    // -130..0 dBm, with CRSF (rx/crsf.c) and with MAVLink alike (rx/mavlink.c:
    // RADIO_STATUS remrssi, ELRS's antenna 1). Shown as the ELRS telemetry
    // widget's RANGE: 0 % at -50 dBm, 100 % at the packet rate's sensitivity
    // (FUI_ELRS_SENS_DBM, default -105 = 2.4 GHz 333 Hz Full / 500 Hz; 250 Hz
    // -108, 150 Hz -112, 50 Hz -115). Not capped: over 100 is past the limit.
    // Like the widget it does not know dynamic power: the radio raises its
    // power as the range climbs, and the range falls back. ArduPilot: as sent.
    static const float sens = [] {
        const char* e = std::getenv("FUI_ELRS_SENS_DBM");
        const float d = e && *e ? (float)std::atof(e) : -105.0f;
        return d < -60 && d > -140 ? d : -105.0f;
    }();
    const bool range = rc && !v.ardupilot;
    int rc_pct = v.rc_signal;
    if (range) {
        const float dbm = std::min(v.rc_signal * 1.3f - 130.0f, -50.0f);
        rc_pct = std::min(199, (int)std::lround(100 * (dbm + 50) / (sens + 50)));
    }
    canopy::Figure rc_fig;
    rc_fig.shown = rc_fig.known = true;
    rc_fig.value = rc ? std::to_string(rc_pct) : "--";
    rc_fig.unit = range ? "% RC RANGE" : "% RC";
    rc_fig.alert = range ? (rc_pct >= 85 ? 2 : rc_pct >= 70 ? 1 : 0)
                         : (rc && rc_pct < 20 ? 2 : rc && rc_pct < 40 ? 1 : 0);
    left.figures[2] = rc_fig;
    const bool pack = view_fresh(v.battery_at, t);
    if (pack && v.left >= 0 && v.left <= 100) {
        const auto cell = left.tracks[0];
        left.tracks[0] = track("BATT", std::to_string(v.left) + "%", true, v.left / 100.0f, cell.alert);
        left.tracks[0].blink = cell.blink;
    } else if (pack && v.cells > 0 && v.volts > 0.5f) {
        left.tracks[0].value = num("%.2fV", v.volts / v.cells);
    }
    // SAG: how far the cell is under the pack's rest voltage, full at 0.5 V (ui/hud_battery.hpp CellSag)
    if (left.tracks[1].shown && left.tracks[1].label == "SAG")
        left.tracks[1].value = pack && v.cells > 0 ? num("%.2fV", left.tracks[1].level * 0.5f) : "--";
    // and beside the volts, as "4.10 V -0.18" (no down arrow in the font)
    if (pack && v.cells > 0 && left.tracks[1].shown && left.tracks[1].label == "SAG")
        for (auto& f : left.figures)
            if (f.shown && f.unit == "V" && left.tracks[1].level * 0.5f >= 0.02f)
                f.unit = num("V -%.2f", left.tracks[1].level * 0.5f);
    const bool sats = view_fresh(v.gps_at, t);
    left.rows[0] = row(canopy::RowIcon::Drone,
                       {{pack && v.mah > 0 ? std::to_string(v.mah) : "--", "mAh"},
                        {sats ? std::to_string(v.sats) : "--", " SAT", sats && v.sats < 6 ? 2 : 0},
                        // the fix, as GPS_RAW_INT says it (Betaflight only tells
                        // fix or none: wyvern-air sends that as 3D or 1)
                        {!sats ? "--" : v.fix <= 1 ? "NO FIX" : v.fix == 2 ? "2D" : v.fix == 3 ? "3D"
                                 : v.fix == 4 ? "DGPS" : v.fix == 5 ? "RTK FLOAT" : "RTK",
                         "", sats && v.fix <= 1 ? 2 : sats && v.fix == 2 ? 1 : 0}});
    const bool cpu = air && v.cpu >= 0, soc = air && v.temperature != 127;
    std::vector<Cell> cam = {
        {cpu ? std::to_string(v.cpu) : "--", "% CPU", cpu && v.cpu >= 95 ? 2 : cpu && v.cpu >= 85 ? 1 : 0},
        {soc ? std::to_string(v.temperature) : "--", "\xc2\xb0" "C SOC", soc ? canopy::temperature_alert((float)v.temperature) : 0}};
    if (air && v.night) cam.push_back({"NIGHT", ""});
    left.rows[1] = row(canopy::RowIcon::Drone, cam);
    // right, the video link (OpenIPC) only. Big: the margin left - where aalink's
    // quality stands between its lowest rung's threshold (22 %: under it there
    // is no slower MCS to fall back on, the picture breaks) and its top one
    // (62 %), the 8812CU's rows in aalink.conf - with the packets lost beside it.
    // The tracks: the receiver's two antennas. Rows: what the air unit sends,
    // then what arrives here.
    const bool link = view_fresh(v.link_at, t);
    constexpr int kFloor = 22, kTop = 62;
    canopy::Figure margin;
    margin.shown = true;
    margin.unit = "% LINK";
    // mabur's camera does not send back what we receive (aalink does): the best
    // of our own antennas then, the figure aalink's is made from
    int heard = air ? v.signal_ground : 255;
    if (heard == 255 && link)
        for (int s : {v.signal_a, v.signal_b})
            if (s >= 0 && s <= 100 && (heard == 255 || s > heard)) heard = s;
    if (heard != 255) {
        const int m = std::clamp((heard - kFloor) * 100 / (kTop - kFloor), 0, 100);
        margin.known = true;
        margin.value = std::to_string(m);
        margin.alert = m < 15 ? 2 : m < 35 ? 1 : 0;
    }
    right.figures[0] = margin;
    canopy::Figure loss;
    loss.shown = true;
    loss.known = link;
    loss.value = link ? num("%.1f", v.loss / 10.0) : "--";              // per mille from the VRX
    loss.unit = "% LOSS";
    right.figures[1] = loss;
    right.figures[2] = canopy::Figure{};
    // 255: the VRX does not know (no camera); the tracks take 0..1 only
    const bool ant_a = link && v.signal_a >= 0 && v.signal_a <= 100;
    const bool ant_b = link && v.signal_b >= 0 && v.signal_b <= 100;
    // the two antennas weigh the same: one height for both
    constexpr uint8_t kAntenna = 6;
    // coloured by their own level: the 8812's percent is about dBm + 100, so
    // red under 20 (-80 dBm, where the low MCS start to break), amber under 35
    auto ant_alert = [](bool known, int pct) { return !known ? 0 : pct < 20 ? 2 : pct < 35 ? 1 : 0; };
    right.tracks[0] = track("ANT A", ant_a ? std::to_string(v.signal_a) + "%" : "--", ant_a, v.signal_a / 100.0f,
                            ant_alert(ant_a, v.signal_a));
    right.tracks[1] = track("ANT B", ant_b ? std::to_string(v.signal_b) + "%" : "--", ant_b, v.signal_b / 100.0f,
                            ant_alert(ant_b, v.signal_b));
    right.tracks[0].height = right.tracks[1].height = kAntenna;
    right.tracks[1].segments = right.tracks[0].segments;
    std::vector<Cell> sent = {{air && v.mcs != 255 ? std::to_string(v.mcs) : "--", " MCS"}};
    // its power in dBm, shown in mW as fpvOS shows its own ("25mW"). mabur leaves
    // it to the chip and cannot say it: the channel's width then, which it changes
    // with the signal (20 MHz: far, 40: near)
    if (air && !std::isfinite(v.power))
        sent.push_back({v.width == 20 || v.width == 40 ? std::to_string(v.width) : "--", "MHz"});
    else
        sent.push_back({air ? std::to_string((int)std::lround(std::pow(10.0f, v.power / 10))) : "--", "mW"});
    sent.push_back({u.model.backend.link.video_mbps > 0.05f ? num("%.1f", u.model.backend.link.video_mbps) : "--", "Mbps"});
    right.rows[0] = row(canopy::RowIcon::Drone, sent);
    const bool sized = pictures && video.height > 0;
    std::vector<Cell> seen = {{sized ? std::to_string(video.height) : "--", "p"}};
    if (sized && video.fps > 0) seen.push_back({std::to_string(video.fps), "fps"});
    if (u.options.latency)
        for (auto& c : latency_cells(u, pictures, now)) seen.push_back(c);
    right.rows[1] = row(canopy::RowIcon::Goggles, seen);
    // the flight mode as the right blade's word, when fpvOS has none to say
    if (d.panels[1].state.empty() && view_fresh(v.craft_at, t) && v.mode[0]) {
        d.panels[1].state = v.mode;
        d.panels[1].state_opacity = 1;
    }
}

int fresh(int64_t at, uint64_t now) { return view_fresh(at, (int64_t)now); }

void flight(const craft_view& v, uint64_t now, BfTelem& t) {
    t = BfTelem{};
    if (!fresh(v.heard_at, now)) return;
    if (fresh(v.armed_at, now)) t.arm = v.armed;
    if (fresh(v.battery_at, now) && v.volts > 0.5f) {
        t.have_pack_v = true;
        t.have_amps = std::isfinite(v.amps);
        t.pack_v = v.volts;
        t.amps = v.amps;
        t.have_cell_v = v.cells > 0;
        t.cell_v = v.cells > 0 ? v.volts / (float)v.cells : 0;
        t.have_batt_pct = v.left >= 0;
        t.batt_pct = v.left;
    }
    if (fresh(v.altitude_at, now)) { t.have_alt = true; t.alt_m = v.altitude; }
    if (fresh(v.speed_at, now)) { t.have_speed = true; t.speed_kmh = v.speed * 3.6f; }
    if (fresh(v.gps_at, now)) { t.have_gps = true; t.gps_fix = v.fix >= 3 ? 2 : v.fix == 2; t.sats = v.sats; }
    if (fresh(v.craft_at, now) && v.mode[0]) {
        t.have_mode = true;
        std::strncpy(t.mode, v.mode, sizeof(t.mode) - 1);
    }
    if (fresh(v.rc_at, now) && v.rc_signal >= 0) { t.have_rssi = true; t.rssi_pct = v.rc_signal; }
    t.stamp_us = (uint64_t)v.heard_at;
}

void tricks(Ui& u, const craft_view& v, uint64_t now);

void state(Ui& u, const craft_view& v, uint64_t now) {
    BackendState& b = u.model.backend;
    const uint64_t frame = u.frame_at.load(), frames = u.frames.load();
    const bool video = frame && now - frame < 2000000;

    flight(v, now, b.flight);
    b.media.video_monitored = true;
    b.media.video_stamp_us = frame;
    b.vrx.connected = video || fresh(v.heard_at, now);
    b.vrx.stamp_us = b.vrx.connected ? now : 0;
    const bool air = fresh(v.air_at, now);
    // the link is up with the camera or its pictures, not with the VRX alone:
    // until then fpvOS shows its idle screen, no HUD
    b.vrx.mcs = air && v.mcs != 255 ? v.mcs : air || video ? 0 : -1;
    b.link.vtx_temperature_valid = air && v.temperature != 127;
    b.link.vtx_temperature_c = (float)v.temperature;
    b.link.air_live_dbm = air && std::isfinite(v.power) ? (int)std::lround(v.power) : 0;
    b.link.air_power_mw = air && std::isfinite(v.power) ? (int)std::lround(std::pow(10.0f, v.power / 10)) : 0;
    b.controls.clear();
    {
        std::lock_guard<std::mutex> hold(u.lock);
        u.air.update(b, air, now);
    }
    fpvos_menu::controls(b, u.host, u.options, air);
    tricks(u, v, now);
    b.link_level = fresh(v.link_at, now) && v.level <= 2 ? v.level : video && now - frame < 400000 ? 0 : -1;
    if (frames != u.frames_seen) {
        u.frames_seen = frames;
        u.model.reveal.picture(now, true, b.link.video_mbps, 0);
    }
    u.model.reveal.tick(now, true);
}

// HUD > Trick Score (ui/trick_score.hpp, motion/tricks.hpp), as the VRX
// Pro's app does it (app/ascent_main.cpp): the flight from arming to
// disarming, the menu's rows, what the view draws, and a new best kept.
void tricks(Ui& u, const craft_view& v, uint64_t now) {
    BackendState& b = u.model.backend;
    auto& t = motion::Tricks::get();
    const int64_t now_ms = (int64_t)(now / 1000);
    const int armed = fresh(v.armed_at, now) ? v.armed != 0 : 0;
    if (armed != u.tricks_armed) {
        t.set_armed(armed, now_ms);
        u.tricks_armed = armed;
    }
    kestrel_ui::trick_score::controls(b);
    b.trick_library = u.trick_library;
    if (u.model.menu_open || u.model.library_open || b.trick_library_stats.empty())
        kestrel_ui::trick_score::library_stats(b);
    const motion::TrickView tv = t.view(now_ms);
    auto& ts = b.tricks;
    ts.on = tv.on; ts.flying = tv.flying; ts.have_last = tv.have_last; ts.summary = tv.summary;
    ts.new_best = tv.ended.new_best; ts.stats_page = false;
    ts.score = tv.score; ts.best = tv.best; ts.tricks = tv.tricks;
    ts.combo_n = tv.combo_n; ts.combo_mult = motion::TrickScore::mult(std::max(1, tv.combo_n));
    ts.combo_points = tv.combo_points;
    ts.last_points = tv.last.points; ts.last_name = tv.have_last ? tv.last.name : "";
    ts.banked_points = tv.banked_points; ts.banked_n = tv.banked_n;
    ts.banked_mult = motion::TrickScore::mult(std::max(1, tv.banked_n));
    ts.score_before = tv.score_before;
    ts.ended_score = tv.ended.score; ts.ended_tricks = tv.ended.tricks; ts.ended_best_combo = tv.ended.best_combo;
    ts.best_trick = tv.ended.best_trick;
    ts.now_ms = now_ms; ts.combo_until_ms = tv.combo_until_ms; ts.combo_ms = motion::TrickScore::kComboMs;
    ts.last_ms = tv.last_ms; ts.banked_ms = tv.banked_ms; ts.summary_ms = tv.summary_ms;
    ts.summary_for_ms = motion::Tricks::kSummaryMs;
    kestrel_ui::trick_score::save(u.settings);   // a new best, the tricks' records
}

// The trick library's tricks, each flown once for its animation (as
// app/ascent_main.cpp hands them to the view).
std::shared_ptr<const std::vector<TrickLibraryMove>> trick_library() {
    auto lib = std::make_shared<std::vector<TrickLibraryMove>>();
    for (const auto& m : motion::trick_moves()) {
        TrickLibraryMove e;
        char name[48];
        motion::trick_move_name(m, name, sizeof(name));
        e.name = name; e.how = m.how; e.reads = m.reads; e.multi = m.multi; e.level = motion::trick_move_level(m);
        for (int k = 0; k < 3; k++) e.points[k] = motion::trick_move_points(m, k + 1);
        for (const auto& q : motion::fly_move(m, 60)) {
            e.poses.insert(e.poses.end(), q.R, q.R + 9);
            e.poses.insert(e.poses.end(), q.p, q.p + 3);
            e.poses.insert(e.poses.end(), {q.pitch, q.yaw, q.roll, q.thrust});
        }
        lib->push_back(std::move(e));
    }
    return lib;
}

// DVR > Record on Arm (ui/record_on_arm.hpp), on the craft's arm state as
// this menu has it (its MAVLink: ArduPilot's, or Betaflight's through
// wyvern-air), the recording carried out by the program: "record" 1 starts
// one, 2 starts one with no failure tone (a repeat), 0 stops it.
void record_on_arm(Ui& u, uint64_t now) {
    if (!(u.host.can & FUI_CAN_RECORD) || !u.apply) return;
    const MediaState& media = u.model.backend.media;
    const auto act = u.on_arm.update(now / 1000, u.controller.arm_state(now), u.model.rec_on_arm, media.recording,
                                     media.recording_id);
    if (act == RecordOnArm::Action::Start) u.apply(u.apply_ctx, fpvos_menu::kRecord, u.on_arm.starts() > 1 ? 2 : 1);
    else if (act == RecordOnArm::Action::Stop) u.apply(u.apply_ctx, fpvos_menu::kRecord, 0);
}

void compose(Ui& u) {
    const auto& below = u.instruments.pixels();
    const auto& above = u.screen.pixels;
    for (size_t i = 0; i < u.out.size(); i++) {
        const uint32_t s = above[i], a = s >> 24;
        if (!a) { u.out[i] = below[i]; continue; }
        if (a == 255) { u.out[i] = s; continue; }
        const uint32_t d = below[i], k = 255 - a;
        uint32_t o = std::min(255u, a + ((d >> 24) * k + 127) / 255) << 24;
        for (int c = 0; c < 24; c += 8)
            o |= std::min(255u, (((s >> c) & 255) * a + ((d >> c) & 255) * k + 127) / 255) << c;
        u.out[i] = o;
    }
}

}  // namespace

int fui_open(const char* assets, const char* settings, FuiApply apply, FuiSend send, void* ctx) {
    static bool once;
    try {
        if (!once) lv_init();
        once = true;
        g = std::make_unique<Ui>(assets);
        Ui& u = *g;
        u.settings.load(settings);
        MenuCaps& m = u.model.menu;
        m.live_preferences = true;
        m.hud.instruments = true;
        m.hud.styles = canopy_arena_styles();
        m.own_lists = true;
        m.radio.channel = m.radio.power = m.radio.max_bw = false;
        m.video.scene = false;
        m.video.max_exposure = true;
        fpvos_menu::caps(m);
        u.options = fpvos_menu::load(u.settings);
        kestrel_ui::trick_score::load(u.settings);   // HUD > Trick Score
        u.trick_library = trick_library();
        u.apply = apply;
        u.apply_ctx = ctx;
        u.model.adjust_rows = [&u](int tab, std::vector<MenuRow>& rows, uint64_t now) {
            fpvos_menu::adjust(u.model, tab, rows, u.menu_craft, u.host, (int64_t)now);
        };
        u.model.set_preferences(load_preferences(u.settings));
        u.model.panel_rows = [&u](HudData& d, uint64_t now) { panel_rows(u, d, now); };
        u.controller.save_preferences = [&u](const UiPreferences& p) { store_preferences(u.settings, p); u.settings.flush(); };
        if (send) u.air.send = [send, ctx](const uint8_t* f, int n) { send(ctx, f, n); };
        u.controller.apply_receiver = [&u, apply, ctx](const std::string& id, int value) -> std::string {
            if (u.air.knows(id)) {
                std::lock_guard<std::mutex> hold(u.lock);
                return u.air.apply(id, value);
            }
            if (id == "trick_mode") return kestrel_ui::trick_score::apply(u.settings, value);
            if (fpvos_menu::set_option(u.options, id, value)) {   // fpvOS's own HUD rows
                fpvos_menu::store(u.settings, u.options);
                u.settings.flush();
                return "";
            }
            // The program's: only what it said it does (fui_host).
            const bool offered = (id == fpvos_menu::kRecord && (u.host.can & FUI_CAN_RECORD)) ||
                                 (id == fpvos_menu::kKeyframe && (u.host.can & FUI_CAN_KEYFRAME));
            if (!offered) throw std::runtime_error("Not possible from here yet");
            const char* said = apply ? apply(ctx, id.c_str(), value) : nullptr;
            if (!said) throw std::runtime_error("Not possible from here yet");
            return said;
        };
        return 0;
    } catch (const std::exception& e) {
        g_error = e.what();
        g.reset();
        return -1;
    }
}

const char* fui_error(void) { return g_error.c_str(); }
void fui_close(void) { g.reset(); }

void fui_telemetry(const uint8_t* p, int n, uint64_t now) {
    if (!g) return;
    Ui& u = *g;
    std::lock_guard<std::mutex> hold(u.lock);
    u.now = now;
    mav_feed(&u.in, p, n, [](void* ctx, const struct mav_frame* f) {
        Ui& u = *static_cast<Ui*>(ctx);
        u.air.frame(*f);
        if (craft_view_frame(&u.craft, f, (int64_t)u.now)) u.heard++;
        // HUD > Trick Score: Betaflight's MSP_RAW_IMU, every sample, as
        // wyvern-air passes it on (its gyro 16.4 a deg/s, the tricks'
        // default). Not ArduPilot's own RAW_IMU: other units, 10 a second.
        if (f->id == MSG_RAW_IMU && !u.craft.ardupilot) {
            int16_t acc[3], gyro[3];
            for (int i = 0; i < 3; i++) {
                acc[i] = (int16_t)(f->pay[8 + 2 * i] | f->pay[9 + 2 * i] << 8);
                gyro[i] = (int16_t)(f->pay[14 + 2 * i] | f->pay[15 + 2 * i] << 8);
            }
            motion::Tricks::get().sample_fc((int64_t)u.now, acc, gyro);
        }
    }, &u);
}

void fui_frame(uint64_t now) {
    if (!g) return;
    g->frame_at = now;
    g->frames++;
}

void fui_facts(const FuiFacts* f, uint64_t now) {
    if (!g) return;
    Model& m = g->model;
    BackendState& b = m.backend;
    b.link.video_mbps = (float)f->mbps;
    b.video = {g->frame_at.load(), f->width, f->height, f->fps, -1, -1};
    b.media.recording_known = true;
    b.media.recording = f->recording;
    b.media.recording_id = f->recording_name ? f->recording_name : "";
    if (f->version) m.version = f->version;
    (void)now;
}

void fui_latency(const FuiLatency* l, uint64_t now) {
    if (!g || !l) return;
    g->lat_ms = l->ms;
    g->lat_quality = l->quality;
    g->lat_label = l->label ? l->label : "";
    g->peer_ms = l->peer_ms;
    g->peer_quality = l->peer_quality;
    g->peer_fps = l->peer_fps;
    g->lat_at = now;
}

void fui_host(unsigned can) {
    if (g) g->host.can = can & (FUI_CAN_RECORD | FUI_CAN_KEYFRAME);
}

void fui_info(const char* key, const char* value) {
    if (!g || !key || !*key) return;
    g->host.info[key] = value ? value : "";
}

void fui_key(FuiKey key, int repeat) {
    static const Key keys[] = {Key::Menu, Key::Up, Key::Down, Key::Left, Key::Right, Key::Enter, Key::Back};
    if (g && key >= 0 && key <= FUI_BACK) g->controller.key(keys[key], repeat != 0);
}

int fui_menu_open(void) { return g && (g->model.menu_open || g->model.scene != SceneMode::Live); }

int fui_draw(uint64_t now) {
    if (!g) return 0;
    Ui& u = *g;
    craft_view v;
    uint64_t heard;
    {
        std::lock_guard<std::mutex> hold(u.lock);
        v = u.craft;
        heard = u.heard;
    }
    u.menu_craft = v;
    try {
        state(u, v, now);
        u.controller.tick(now);
        record_on_arm(u, now);
        u.view->update(now);
        if (u.lvgl_at && now > u.lvgl_at) lv_tick_inc((uint32_t)((now - u.lvgl_at) / 1000));
        u.lvgl_at = now;
        lv_refr_now(u.screen.display);
    } catch (const std::exception& e) {      // a missing picture, say: the video goes on
        g_error = e.what();
        fprintf(stderr, "fpvos_ui: %s\n", e.what());
    }
    const bool show = u.model.instruments && u.model.show_hud && !u.model.menu_open &&
                      u.model.reveal.state() == VideoReveal::State::Live && fresh(v.heard_at, now);
    // New values, or a figure going stale, or a warning blinking.
    const bool due = show != u.had_instruments || (show && (heard != u.shown || now - u.instruments_at > 125000));
    if (due) {
        const HudTheme& t = hud_theme_at(u.model.theme);
        instruments::Look l{};
        l.frustum_w = (float)FUI_W / FUI_H;
        l.frustum_h = 1;
        std::copy(t.text, t.text + 3, l.text);
        std::copy(t.accent, t.accent + 3, l.accent);
        std::copy(t.warn, t.warn + 3, l.warn);
        std::copy(t.crit, t.crit + 3, l.crit);
        u.instruments.clear_frame();
        if (show) {
            // HUD > Map Range scales the ring's own reach; HUD > Map OFF: the
            // ring without its picture (instruments.cpp draws the rest).
            l.ring_m = instruments::ring_metres(v, (int64_t)now) * fpvos_menu::map_scale(u.options);
            if (u.options.map) u.map->prepare(u.instruments, v, (int64_t)now, l);
            instruments::draw(u.instruments, v, (int64_t)now, l);
        }
        u.had_instruments = show;
        u.shown = heard;
        u.instruments_at = now;
    }
    const bool changed = due || u.screen.changed;
    u.screen.changed = false;
    if (changed) compose(u);
    return changed;
}

const uint32_t* fui_pixels(void) { return g ? g->out.data() : nullptr; }
