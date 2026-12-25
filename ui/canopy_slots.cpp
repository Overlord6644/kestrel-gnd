#include "ui/canopy_slots.hpp"
#include "ui/canopy.hpp"
#include "ui/hud_battery.hpp"
#include <algorithm>
#include <cstdio>

namespace canopy {
namespace {
std::string format(const char* f, double v) {
    char text[48]; std::snprintf(text, sizeof(text), f, v); return text;
}
const char* const kSlotIds[kSlots] = {"big", "small", "small2", "bar1", "bar2", "row1", "row2"};
}  // namespace

const char* slot_id(Slot s) { return kSlotIds[int(s)]; }
const char* side_id(int side) { return side == 0 ? "left" : "right"; }

const std::vector<FieldInfo>& fields() {
    static const std::vector<FieldInfo> all = {
        {Field::Voltage, "voltage", Kind::Figure, "Battery voltage"},
        {Field::Current, "current", Kind::Figure, "Current draw"},
        {Field::Speed, "speed", Kind::Figure, "Ground speed"},
        {Field::Distance, "distance", Kind::Figure, "Distance (link)"},
        {Field::Snr, "snr", Kind::Figure, "Video link SNR"},
        {Field::Altitude, "altitude", Kind::Figure, "Altitude"},
        {Field::LinkQuality, "link_quality", Kind::Figure, "RC link quality"},
        {Field::Rssi, "rssi", Kind::Figure, "RC RSSI"},
        {Field::BatteryPercent, "battery_percent", Kind::Figure, "Battery remaining"},
        {Field::Satellites, "satellites", Kind::Figure, "GPS satellites"},
        {Field::FlightTimer, "flight_timer", Kind::Figure, "Flight timer"},
        {Field::CellTrack, "cell", Kind::Track, "CELL: cell voltage"},
        {Field::SagTrack, "sag", Kind::Track, "SAG: voltage sag"},
        {Field::RcTrack, "rc", Kind::Track, "RC: control link"},
        {Field::VideoTrack, "video", Kind::Track, "VIDEO: video link range"},
        {Field::BatteryTrack, "battery", Kind::Track, "BATT: battery remaining"},
        {Field::FlightRow, "flight", Kind::Row, "Flight mode and distance"},
        {Field::GoggleRow, "receiver", Kind::Row, "Receiver: temperature, TX power, supply"},
        {Field::AirUnitRow, "air_unit", Kind::Row, "Air unit: channel, power, temperature"},
        {Field::VideoRow, "video_link", Kind::Row, "Video: bitrate, latency, mode"},
    };
    return all;
}
const FieldInfo* field_info(Field f) {
    for (const auto& i : fields()) if (i.field == f) return &i;
    return nullptr;
}
const char* field_id(Field f) {
    const auto* i = field_info(f);
    return i ? i->id : "none";
}
Field field_from_id(const std::string& id, Kind kind, bool* ok) {
    if (ok) *ok = id == "none";
    if (id == "none") return Field::None;
    for (const auto& i : fields())
        if (id == i.id && i.kind == kind) { if (ok) *ok = true; return i.field; }
    return Field::None;
}

Layout default_layout() {
    Layout l;
    l.slots[0] = {Field::Voltage, Field::Current, Field::None, Field::CellTrack, Field::SagTrack,
                  Field::FlightRow, Field::GoggleRow};
    l.slots[1] = {Field::Speed, Field::Distance, Field::Snr, Field::RcTrack, Field::VideoTrack,
                  Field::AirUnitRow, Field::VideoRow};
    return l;
}
std::string setting_key(int side, Slot s) {
    return std::string("canopy_") + side_id(side) + "_" + slot_id(s);
}

bool PanelContent::operator==(const PanelContent& o) const {
    auto fig = [](const Figure& a, const Figure& b) {
        return a.shown == b.shown && a.known == b.known && a.value == b.value && a.unit == b.unit &&
               a.alert == b.alert && a.blink == b.blink && a.stale == b.stale;
    };
    auto trk = [](const Track& a, const Track& b) {
        return a.shown == b.shown && a.label == b.label && a.level == b.level && a.segments == b.segments &&
               a.color == b.color && a.alert == b.alert && a.link_alert == b.link_alert && a.blink == b.blink &&
               a.stale == b.stale && a.value == b.value && a.height == b.height;
    };
    auto part = [](const RowPart& a, const RowPart& b) {
        return a.kind == b.kind && a.text == b.text && a.icon == b.icon && a.alert == b.alert && a.gap == b.gap &&
               a.unit == b.unit;
    };
    auto rw = [&](const Row& a, const Row& b) {
        return a.shown == b.shown && a.icon == b.icon && a.parts.size() == b.parts.size() &&
               std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), part);
    };
    for (int i = 0; i < kFigures; ++i) if (!fig(figures[i], o.figures[i])) return false;
    for (int i = 0; i < kTracks; ++i) if (!trk(tracks[i], o.tracks[i])) return false;
    for (int i = 0; i < kRows; ++i) if (!rw(rows[i], o.rows[i])) return false;
    return true;
}

std::string row_text(const Row& r) {
    std::string out;
    for (const auto& p : r.parts) out += part_text(p);
    return out;
}

void FigureHold::apply(Readings& r, uint64_t now) {
    const Readings& h = held_;
    const bool same_kind = any_ &&
        r.fc_fresh == h.fc_fresh && r.per_cell == h.per_cell &&
        r.have_cell_v == h.have_cell_v && r.have_pack_v == h.have_pack_v && r.have_amps == h.have_amps &&
        r.have_speed == h.have_speed && r.have_alt == h.have_alt && r.have_rc == h.have_rc &&
        (r.dist_m < 0) == (h.dist_m < 0) && (r.snr_db < 0) == (h.snr_db < 0) &&
        r.batt_alert == h.batt_alert && r.sag_alert == h.sag_alert && r.link_warn == h.link_warn && r.supply_alert == h.supply_alert;
    if (!same_kind || now < at_ || now - at_ >= hold_us_) {
        held_ = r; at_ = now; any_ = true;
        return;
    }
    r.cell_v = h.cell_v; r.pack_v = h.pack_v; r.amps = h.amps;
    r.speed_kmh = h.speed_kmh; r.alt_m = h.alt_m;
    r.cell_level = h.cell_level; r.sag_level = h.sag_level;
    r.dist_m = h.dist_m; r.snr_db = h.snr_db; r.rc_level = h.rc_level;
    r.range_norm = h.range_norm; r.vrx_volts = h.vrx_volts;
    r.rate_line = h.rate_line;
}

Figure figure(Field f, const Readings& r) {
    Figure out;
    if (f == Field::None) return out;
    out.shown = true;
    auto set = [&](bool known, std::string value, const char* unit) {
        out.known = known;
        if (known) { out.value = std::move(value); out.unit = unit; }
        else out.value = "--";
    };
    switch (f) {
    case Field::Voltage: {
        // Per cell by default: the same number on any pack, where a pack's
        // means nothing until its cells are known.
        const bool have = r.per_cell ? r.have_cell_v : r.have_pack_v;
        set(have, format("%.2f", r.per_cell ? r.cell_v : r.pack_v), "V");
        if (have) { out.alert = r.batt_alert; out.blink = r.batt_alert && r.batt_blink; }
        out.stale = !r.fc_fresh;
        break;
    }
    case Field::Current: set(r.have_amps, format("%.1f", r.amps), "A"); out.stale = !r.fc_fresh; break;
    case Field::Speed: set(r.have_speed, format("%.0f", r.speed_kmh), "km/h"); out.stale = !r.fc_fresh; break;
    case Field::Distance: set(r.dist_m >= 0, std::to_string(r.dist_m), "m"); break;
    case Field::Snr: set(r.snr_db >= 0, format("%.0f", r.snr_db), "dB"); break;
    case Field::Altitude: set(r.have_alt, format("%.0f", r.alt_m), "m"); out.stale = !r.fc_fresh; break;
    case Field::LinkQuality: set(r.have_lq, std::to_string(r.lq_pct), "LQ"); out.stale = !r.fc_fresh; break;
    case Field::Rssi:
        if (r.have_dbm) set(true, std::to_string(r.rssi_dbm), "dBm");
        else set(r.have_rssi, std::to_string(r.rssi_pct), "RSSI");
        out.stale = !r.fc_fresh;
        break;
    case Field::BatteryPercent: set(r.have_batt_pct, std::to_string(r.batt_pct), "%"); out.stale = !r.fc_fresh; break;
    case Field::Satellites: set(r.have_gps, std::to_string(r.sats), "SAT"); out.stale = !r.fc_fresh; break;
    case Field::FlightTimer: {
        char t[24]; std::snprintf(t, sizeof(t), "%d'%02d\"", r.timer_s / 60, r.timer_s % 60);
        set(r.have_timer, t, ""); out.stale = !r.fc_fresh;
        break;
    }
    default: out.shown = false; break;
    }
    return out;
}

Track track(Field f, const Readings& r) {
    Track out;
    out.shown = true;
    switch (f) {
    case Field::CellTrack:
        // 3.30 V empty to 4.20 V full; under the pack's warning never empty,
        // so the colour has something to show on.
        out.label = "CELL";
        out.level = r.have_cell_v ? r.cell_level : 0;
        if (r.batt_alert && r.have_cell_v) {
            out.level = std::max(kestrel_ui::kWarnedCellLevel, out.level);
            out.alert = r.batt_alert; out.blink = r.batt_blink;
        }
        out.stale = !r.fc_fresh;
        break;
    case Field::SagTrack:
        // How far the cell is below the pack's rest voltage (CellSag): the
        // headline's reading as stress rather than state; in the warn
        // colour while the sag warning holds.
        out.label = "SAG"; out.level = r.have_cell_v ? r.sag_level : 0;
        out.color = TrackColor::Accent; out.stale = !r.fc_fresh;
        if (r.sag_alert && r.have_cell_v) out.alert = r.sag_alert;
        break;
    case Field::RcTrack:
        out.label = r.rc_label; out.level = r.have_rc ? r.rc_level : 0;
        break;
    case Field::VideoTrack:
        // The range left (the warning's own blocks), in its colour once it warns.
        out.label = "VIDEO"; out.level = r.range_norm; out.color = TrackColor::Accent;
        out.link_alert = r.link_warn; out.segments = kSegmentsThin;
        break;
    case Field::BatteryTrack:
        out.label = "BATT"; out.level = r.have_batt_pct ? r.batt_pct / 100.0f : 0;
        if (r.batt_alert && r.have_batt_pct) { out.alert = r.batt_alert; out.blink = r.batt_blink; }
        out.stale = !r.fc_fresh;
        break;
    default: out.shown = false; break;
    }
    out.level = std::clamp(out.level, 0.0f, 1.0f);
    return out;
}

Row row(Field f, const Readings& r) {
    Row out;
    out.shown = true;
    auto text = [&](std::string t, int alert = 0, uint8_t gap = 0) {
        RowPart p; p.text = std::move(t); p.alert = alert; p.gap = gap; out.parts.push_back(std::move(p));
    };
    switch (f) {
    case Field::FlightRow:
        // What the aircraft is doing, and how far away it is doing it.
        out.icon = RowIcon::Drone;
        if (r.have_mode && !r.mode.empty()) text(r.mode);
        if (r.dist_m >= 0) {
            RowPart bullet; bullet.kind = RowPart::Kind::Bullet; bullet.text = "\xE2\x80\xA2"; bullet.gap = 10;
            out.parts.push_back(bullet);
            RowPart icon; icon.kind = RowPart::Kind::Icon; icon.icon = RowIcon::Distance; icon.gap = 10;
            out.parts.push_back(icon);
            text(r.dist_m >= 1000 ? format("%.2fkm", r.dist_m / 1000.0) : std::to_string(r.dist_m) + "m", 0, 10);
        }
        break;
    case Field::GoggleRow:
        // This receiver: its temperature, the TX power it pushes, its supply.
        out.icon = RowIcon::Goggles;
        if (r.have_vrx_temp) text(format("%.0fC", r.vrx_temp_c), temperature_alert(r.vrx_temp_c));
        else text("--C");
        if (!r.vrx_pwr.empty()) text(" \xE2\x80\xA2 " + r.vrx_pwr);
        if (r.vrx_volts > 0.5f) text(format("%.1fV", r.vrx_volts), r.supply_alert, 16);
        break;
    case Field::AirUnitRow:
        // The channel and how wide the link is on it, the power, the temperature.
        out.icon = RowIcon::Drone;
        if (!r.vtx_head.empty()) text(r.vtx_head);
        if (!r.vtx_temp.empty()) text(r.vtx_temp, r.vtx_temp_alert);
        break;
    case Field::VideoRow:
        // Rate, latency and mode, read against each other.
        out.icon = RowIcon::Goggles;
        if (!r.rate_line.empty()) text(r.rate_line);
        break;
    default: out.shown = false; break;
    }
    return out;
}

std::array<PanelContent, 2> content(const Layout& layout, const Readings& r) {
    std::array<PanelContent, 2> out;
    for (int side = 0; side < 2; ++side) {
        auto& p = out[side];
        for (int i = 0; i < kFigures; ++i) p.figures[i] = figure(layout.at(side, Slot(int(Slot::Big) + i)), r);
        for (int i = 0; i < kTracks; ++i) p.tracks[i] = track(layout.at(side, Slot(int(Slot::Bar1) + i)), r);
        for (int i = 0; i < kRows; ++i) p.rows[i] = row(layout.at(side, Slot(int(Slot::Row1) + i)), r);
    }
    return out;
}

}  // namespace canopy
