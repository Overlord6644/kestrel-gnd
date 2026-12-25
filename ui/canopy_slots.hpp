#pragma once
// The canopy's spots and what each one shows, for both of its renderers (the
// VRX Pro's GLES OSD in hud/hud_canopy.cpp, the AR9311s' LVGL HUD in
// ui_lvgl/hud_view.cpp). Each blade has seven spots:
//
//   big     the headline figure, at the screen edge
//   small   a smaller figure after it, inboard        (the state word lines up on it)
//   small2  another after that
//   bar1    the thick track                           (its name before it)
//   bar2    the thin track under it
//   row1    the upper detail row, its icon outboard
//   row2    the lower detail row
//
// and the user picks what each shows, or nothing (Layout, kept as one
// settings key a spot: canopy_<left|right>_<spot>, the field's id). A spot
// takes a field of its own kind only: a figure in big/small/small2, a track
// in bar1/bar2, a row in row1/row2. Unknown or misplaced ids read as the
// spot's default, so a file written by a newer receiver still draws.
//
// The engines never decide what a spot holds: content() turns this
// receiver's readings (Readings, which each engine fills from its own
// sources) into what each spot draws (PanelContent), in words and levels,
// and the engines only lay that out.
#include "ui/canopy.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace canopy {

enum class Slot : uint8_t { Big, Small, Small2, Bar1, Bar2, Row1, Row2 };
constexpr int kSlots = 7, kFigures = 3, kTracks = 2, kRows = 2;
enum class Kind : uint8_t { Figure, Track, Row };
constexpr Kind slot_kind(Slot s) {
    return s <= Slot::Small2 ? Kind::Figure : s <= Slot::Bar2 ? Kind::Track : Kind::Row;
}
const char* slot_id(Slot s);            // "big", "small", ...
const char* side_id(int side);          // 0 "left", 1 "right"

enum class Field : uint8_t {
    None,
    // Figures
    Voltage, Current, Speed, Distance, Snr, Altitude, LinkQuality, Rssi, BatteryPercent, Satellites, FlightTimer,
    // Tracks
    CellTrack, SagTrack, RcTrack, VideoTrack, BatteryTrack,
    // Rows
    FlightRow, GoggleRow, AirUnitRow, VideoRow,
};
struct FieldInfo {
    Field field;
    const char* id;      // the settings' word for it
    Kind kind;
    const char* name;    // the configurator's
};
// Every field but None, figures first, then tracks, then rows.
const std::vector<FieldInfo>& fields();
const FieldInfo* field_info(Field f);
// The field `id` names, if it is one a spot of `kind` takes: None for "none"
// and for anything else (ok false then, unless it was "none").
Field field_from_id(const std::string& id, Kind kind, bool* ok = nullptr);
const char* field_id(Field f);          // "none" for None

struct Layout {
    // [side][slot], side 0 the left blade.
    std::array<std::array<Field, kSlots>, 2> slots{};
    Field at(int side, Slot s) const { return slots[side][int(s)]; }
    Field& at(int side, Slot s) { return slots[side][int(s)]; }
    bool operator==(const Layout& o) const { return slots == o.slots; }
    bool operator!=(const Layout& o) const { return !(*this == o); }
};
// The canopy as it always was: the aircraft's pack on the left, its speed and
// the links on the right.
Layout default_layout();
// canopy_<side>_<slot>: the settings key of one spot.
std::string setting_key(int side, Slot s);

// ---- what a spot draws ----------------------------------------------------

// A figure: value then unit. known false: "--", in the quiet colour (only the
// big spot draws one; a smaller spot with nothing to show is left out).
// alert 1/2: the theme's warn/crit (the flight pack's warning), blink: dimmed
// this frame. stale: the flight controller has gone quiet (drawn at 0.75).
struct Figure {
    bool shown = false, known = false;
    std::string value, unit;
    int alert = 0;
    bool blink = false, stale = false;
};
// A track's colour: the theme's data colour (the name in its text colour), or
// its accent (the name in the same).
enum class TrackColor : uint8_t { Data, Accent };
struct Track {
    bool shown = false;
    std::string label;
    float level = 0;            // 0..1
    int segments = 20;
    TrackColor color = TrackColor::Data;
    int alert = 0;              // the theme's warn/crit, name and track (the flight pack)
    int link_alert = 0;         // amber/red, name and track (the video link's warning)
    bool blink = false, stale = false;
    // The track's reading after its name ("SAG 0.18V"): the name quiet, the
    // reading in the text colour. Not on the wire: written into the label.
    std::string value;
    // Its height in design rows, 0: by its place (the first 9, the second 4).
    // Two tracks of the same weight (a receiver's two antennas) take the same.
    uint8_t height = 0;
};
// A track's words as one string (the label, then its reading): for the wire,
// the logs and an engine that draws them in one colour.
inline std::string track_text(const Track& t) {
    return t.value.empty() ? t.label : t.label.empty() ? t.value : t.label + " " + t.value;
}
enum class RowIcon : uint8_t { None, Drone, Goggles, Distance };
// One piece of a row: text, a dimmed bullet, or an icon; alert 1/2 amber/red
// (temperatures, the receiver's supply). gap: the space before it, in tenths
// of the row's gap (8 design px), never before the first piece.
struct RowPart {
    enum class Kind : uint8_t { Text, Bullet, Icon };
    Kind kind = Kind::Text;
    std::string text;
    RowIcon icon = RowIcon::None;
    int alert = 0;
    uint8_t gap = 0;
    // What the value is counted in ("mAh", "°C SOC", "MCS"), after it, a step
    // smaller and quiet whatever the alert (that colours the value). Not on
    // the wire: written after the text.
    std::string unit;
};
// A piece's words as one string: for the wire, the logs and an engine that
// draws them in one colour.
inline std::string part_text(const RowPart& p) { return p.text + p.unit; }
// A row: whose reading it is (its icon, outboard), then its pieces in reading
// order. On the right blade the icon is at the screen edge and the pieces end
// against it.
struct Row {
    bool shown = false;
    RowIcon icon = RowIcon::None;
    std::vector<RowPart> parts;
};
struct PanelContent {
    std::array<Figure, kFigures> figures;
    std::array<Track, kTracks> tracks;
    std::array<Row, kRows> rows;
    bool operator==(const PanelContent& o) const;
};

// A figure's unit: a step below its value. The big figure's short units
// (V, A, m) at the smaller figures' value size; its longer ones (km/h, dBm)
// and every smaller figure's at the smallest.
inline float figure_unit_size(bool big, const std::string& unit) {
    return big && unit.size() <= 2 ? kTextUnit : kTextSmall;
}
// The tracks' segments: the VIDEO track counts in twelfths, the others in twentieths.
constexpr int kSegmentsMain = 20, kSegmentsThin = 12;

// This receiver's readings, as the engine that draws them has them. A
// reading's have_ false: not known now (nothing drawn, or "--").
struct Readings {
    bool fc_fresh = false;      // the flight controller spoke in the last 2 s
    bool per_cell = true;       // HUD > Voltage: per cell, or the pack
    bool have_cell_v = false, have_pack_v = false;
    float cell_v = 0, pack_v = 0;
    bool have_amps = false; float amps = 0;
    bool have_speed = false; float speed_kmh = 0;
    bool have_alt = false; float alt_m = 0;
    bool have_lq = false; int lq_pct = 0;
    bool have_rssi = false; int rssi_pct = 0;
    bool have_dbm = false; int rssi_dbm = 0;
    bool have_batt_pct = false; int batt_pct = 0;
    bool have_gps = false; int sats = 0;
    bool have_timer = false; int timer_s = 0;
    bool have_mode = false; std::string mode;
    // The flight pack's warning (ui/hud_battery.hpp: pack_alert, pack_blink_dim).
    int batt_alert = 0; bool batt_blink = false;
    // The sag warning (CellSag::warning): 1 colours the SAG track.
    int sag_alert = 0;
    float cell_level = 0, sag_level = 0;     // cell_level(), CellSag::level()
    int dist_m = -1;                         // the link's ranging, -1 none
    float snr_db = -1;                       // the video link's SNR, -1 none
    // The control link's track, as this receiver judges it.
    std::string rc_label = "RC"; bool have_rc = false; float rc_level = 0;
    float range_norm = 0; int link_warn = 0; // the VIDEO track: the range left, the warning
    // This receiver: its temperature, its own TX power ("25mW", "" none), its
    // supply (0 none) and how that is coloured.
    bool have_vrx_temp = false; float vrx_temp_c = 0;
    std::string vrx_pwr;
    float vrx_volts = 0; int supply_alert = 0;
    // The air unit's row (ui/right_panel_text.hpp vtx_line) and the video row (rate_line).
    std::string vtx_head, vtx_temp; int vtx_temp_alert = 0;
    std::string rate_line;
};

// The readings that move with every telemetry message - the pack under
// throttle, amps, speed, altitude, the link's figures and the video row -
// drawn at most kFigureHoldUs apart. Each change redraws a blade, and the
// AR9311s' recordings capture it again: in a 12-18 flight's tricks these
// alone redrew the HUD 15-20 times a second and took kestrel-gnd past a
// core. Four a second is still faster than a number can be read in flight.
// What a reading is (have_, its unit, a warning) and every other reading
// pass at once, and a change of those takes the held values anew.
constexpr uint64_t kFigureHoldUs = 250000;
class FigureHold {
public:
    void apply(Readings& r, uint64_t now);
    // 0: no hold - the flight replay's "before" (tools/test/flight_replay_test.cpp).
    void set_hold_us(uint64_t us) { hold_us_ = us; any_ = false; }
private:
    uint64_t hold_us_ = kFigureHoldUs;
    Readings held_;
    uint64_t at_ = 0;
    bool any_ = false;
};

// A row's words, its pieces' text run together (icons left out): for logs and tests.
std::string row_text(const Row& r);
Figure figure(Field f, const Readings& r);
Track track(Field f, const Readings& r);
Row row(Field f, const Readings& r);
// Every spot of both blades.
std::array<PanelContent, 2> content(const Layout& layout, const Readings& r);

}  // namespace canopy
