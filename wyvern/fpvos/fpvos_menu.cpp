#include "wyvern/fpvos/fpvos_menu.hpp"
#include "wyvern/fpvos/settings.hpp"
#include "wyvern/fpvos/air_settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

using kestrel_ui::BackendState;
using kestrel_ui::MenuRow;
using kestrel_ui::Model;
using kestrel_ui::ReceiverControl;

namespace fpvos_menu {
namespace {

MenuRow reading(const char* id, const char* name, std::string value, const char* help) {
    MenuRow r;
    r.id = id;
    r.name = name;
    r.value = std::move(value);
    r.help = help;
    return r;
}

MenuRow heading(const char* name) {
    MenuRow r;
    r.id = r.name = name;
    r.heading = true;
    return r;
}

void drop(std::vector<MenuRow>& rows, std::initializer_list<const char*> ids) {
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const MenuRow& r) {
        for (const char* id : ids)
            if (r.id == id) return true;
        return false;
    }), rows.end());
}

// A heading with nothing under it any more goes too.
void drop_bare_headings(std::vector<MenuRow>& rows) {
    for (size_t i = 0; i < rows.size();) {
        if (rows[i].heading && (i + 1 == rows.size() || rows[i + 1].heading)) rows.erase(rows.begin() + long(i));
        else ++i;
    }
}

size_t find(const std::vector<MenuRow>& rows, const char* id) {
    for (size_t i = 0; i < rows.size(); i++)
        if (rows[i].id == id) return i;
    return rows.size();
}

std::string num(const char* fmt, double v) {
    char b[48];
    std::snprintf(b, sizeof(b), fmt, v);
    return b;
}

// The camera's readings (WYVERN_AIR), "--" while not heard; 255, 127, -1 and
// NaN are its "not known".
struct Air {
    bool heard;
    const craft_view& v;
    std::string mcs() const { return heard && v.mcs != 255 ? std::to_string(v.mcs) : "--"; }
    std::string power() const {
        if (!heard || !std::isfinite(v.power)) return "--";
        return std::to_string((int)std::lround(std::pow(10.0f, v.power / 10))) + " mW (" + num("%.0f", v.power) + " dBm)";
    }
    std::string channel() const { return heard && v.channel > 0 ? std::to_string(v.channel) : "--"; }
    std::string temperature() const { return heard && v.temperature != 127 ? std::to_string(v.temperature) + " \xc2\xb0" "C" : "--"; }
    std::string cpu() const { return heard && v.cpu >= 0 ? std::to_string(v.cpu) + " %" : "--"; }
    std::string bitrate() const { return heard && v.kbps > 0 ? num("%.1f Mbps", v.kbps / 1000.0) : "--"; }
};

void info_tab(const Model& m, std::vector<MenuRow>& rows, const craft_view& v, const Host& host, int64_t now) {
    const Air air{view_fresh(v.air_at, now) != 0, v};
    rows.clear();
    rows.push_back(heading("CAMERA"));
    rows.push_back(reading("cam_temp", "SoC Temp", air.temperature(),
                           "The camera's processor, as wyvern-air reads it. Amber from 85 \xc2\xb0" "C, red from 95; "
                           "the camera lowers its frame rate and bitrate when too hot."));
    rows.push_back(reading("cam_cpu", "CPU", air.cpu(), "How busy the camera's processor is."));
    rows.push_back(reading("cam_bitrate", "Video Bitrate", air.bitrate(), "The bitrate the camera's link sets its encoder to now."));
    rows.push_back(reading("cam_night", "Night Mode", !air.heard ? "--" : v.night ? "ON (" + std::to_string(v.night) + ")" : "OFF",
                           "The camera's night settings, chosen with the radio's switch."));
    rows.push_back(heading("LINK"));
    rows.push_back(reading("cam_mcs", "MCS", air.mcs(), "The video link's modulation and coding now: higher is faster, and needs more signal."));
    rows.push_back(reading("cam_power", "TX Power", air.power(), "The camera's radio output now."));
    rows.push_back(reading("cam_channel", "Channel", air.channel(), "The WiFi channel the video link is on."));
    rows.push_back(heading("FLIGHT CONTROLLER"));
    const bool fc = view_fresh(v.armed_at, now) != 0;
    rows.push_back(reading("fc_kind", "Firmware", !fc ? "--" : v.ardupilot ? (v.wing ? "ArduPilot (plane)" : "ArduPilot") : "Betaflight / MSP",
                           "What the camera hears on its flight controller port: MAVLink from ArduPilot, or MSP."));
    rows.push_back(heading("GROUND"));
    if (const auto t = host.info.find("vrx_temp"); t != host.info.end())
        rows.push_back(reading("vrx_temp", "VRX Temp", t->second.empty() ? "--" : t->second + " \xc2\xb0" "C", "This receiver's processor."));
    rows.push_back(reading("ground_app", "Version", m.version, "This program's version and source revision."));
    // wyvern-air does not say its own version over the link yet: no row for it.
}

void radio_tab(const Model& m, std::vector<MenuRow>& rows, const craft_view& v, int64_t now) {
    const Air air{view_fresh(v.air_at, now) != 0, v};
    // The AR8030's rows: Bind, its firmware, its standby. None is this link's.
    rows.clear();
    const char* here = " Read here: the link is not changed from this menu yet.";
    rows.push_back(reading("link_channel", "Channel", air.channel(), ""));
    rows.push_back(reading("link_mcs", "MCS", air.mcs(), ""));
    rows.push_back(reading("link_power", "TX Power", air.power(), ""));
    rows[0].help = std::string("The WiFi channel the video link is on.") + here;
    rows[1].help = std::string("The video link's modulation and coding now, set by the camera's link.") + here;
    rows[2].help = std::string("The camera's radio output now.") + here;
    if (m.backend.controls.count(AirSettings::kChannel))
        rows[0] = m.control_row(AirSettings::kChannel, "Channel",
            "The WiFi channel the video link is on. OK moves the camera and the receiver together: the picture "
            "stops for about half a second. If the camera does not follow, both go back.");
}

}  // namespace

Options load(Settings& s) {
    Options o;
    o.map = s.get(fpvos::setting::map);
    o.map_range = std::clamp(s.get(fpvos::setting::map_range), 0, 2);
    o.latency = s.get(fpvos::setting::latency);
    return o;
}

void store(Settings& s, const Options& o) {
    s.set(fpvos::setting::map, o.map);
    s.set(fpvos::setting::map_range, o.map_range);
    s.set(fpvos::setting::latency, o.latency);
}

float map_scale(const Options& o) { return o.map_range <= 0 ? 0.5f : o.map_range >= 2 ? 2.0f : 1.0f; }

bool set_option(Options& o, const std::string& id, int v) {
    if (id == kMap && (v == 0 || v == 1)) o.map = v;
    else if (id == kMapRange && v >= 0 && v <= 2) o.map_range = v;
    else if (id == kLatency && (v == 0 || v == 1)) o.latency = v;
    else return false;
    return true;
}

void caps(kestrel_ui::MenuCaps& m) {
    m.hud.receiver_battery = false;   // the VRX's supply is not read here; pcpilot has none
    m.serial = false;
    m.dvr.gallery = false;            // the gallery is kestrel's own, not fpvOS's yet
}

void controls(BackendState& b, const Host& host, const Options& o, bool air) {
    auto choice = [&](const char* id, int value, std::vector<kestrel_ui::ReceiverChoice> choices, bool live) {
        ReceiverControl& c = b.controls[id];
        c = {};
        c.known = c.enabled = true;
        c.live = live;
        c.value = value;
        c.choices = std::move(choices);
        return &c;
    };
    choice(kMap, o.map, {{0, "OFF"}, {1, "ON"}}, true);
    choice(kMapRange, o.map_range, {{0, "CLOSE"}, {1, "AUTO"}, {2, "WIDE"}}, true);
    choice(kLatency, o.latency, {{0, "OFF"}, {1, "ON"}}, true);
    if (host.can & kCanRecord) {
        // Applied with OK, not as it is stepped: no recording from a key
        // pressed on the way past.
        ReceiverControl* c = choice(kRecord, b.media.recording, {{0, "OFF"}, {1, "ON"}}, false);
        if (!b.media.recording_failure.empty()) c->warning = b.media.recording_failure;
    }
    if (host.can & kCanKeyframe) {
        ReceiverControl& c = b.controls[kKeyframe];
        c = {};
        c.known = c.action = true;
        c.enabled = air;
        c.text = "ENTER";
        if (!air) c.reason = "Connect an air unit.";
    }
}

void adjust(const Model& m, int tab, std::vector<MenuRow>& rows, const craft_view& v, const Host& host, int64_t now) {
    const bool records = (host.can & kCanRecord) != 0;
    switch (tab) {
    case 0:   // VIDEO: the camera's, its detector, then a keyframe asked for
        if (m.backend.controls.count(AirSettings::kAi)) {
            const size_t after = find(rows, "Rotate");
            rows.insert(rows.begin() + long(after == rows.size() ? after : after + 1),
                m.control_row(AirSettings::kAi, "AI Detection",
                    "The camera looks for objects and boxes them in the picture. OFF: less heat and work "
                    "for the camera. Kept on the camera; the boxes come a few seconds after ON."));
        }
        if (host.can & kCanKeyframe)
            rows.push_back(m.control_row(kKeyframe, "Request Keyframe",
                "Asks the camera for a whole picture now, to clear a picture left broken by lost packets. The "
                "camera sends one by itself when the link asks; this is for when it did not."));
        break;
    case 1:
        radio_tab(m, rows, v, now);
        break;
    case 2: {   // HUD
        // No Betaflight OSD grid in these screens (the camera draws its own
        // msposd OSD, or none). The trick score is there: Betaflight's IMU
        // through wyvern-air (fpvos_ui.cpp); not on ArduPilot, which sends
        // no such samples.
        drop(rows, {"bf_osd"});
        if (v.ardupilot) drop(rows, {"trick_mode", "trick_library"});
        size_t at = find(rows, "instruments");
        if (at == rows.size()) break;   // the HUD off: nothing to set on it
        std::vector<MenuRow> ours;
        ours.push_back(m.control_row(kMap, "Map",
            "The ring's map: the area around the craft, north up, from the map pack, under the compass. OFF: the "
            "compass and home alone."));
        ours.push_back(m.control_row(kMapRange, "Map Range",
            "How far the ring reaches. AUTO widens it with the speed (120 to 500 m); CLOSE is half that, WIDE twice."));
        ours.push_back(m.control_row(kLatency, "Latency",
            "The goggles row's latency figure: from the camera's capture to the picture on this screen."));
        rows.insert(rows.begin() + long(at) + 1, ours.begin(), ours.end());
        break;
    }
    case 4:   // DVR
        drop(rows, {"gallery", "folder", "space", "usb_storage", "format_card", "dvr_on_loss"});
        if (!records) drop(rows, {"record", "rec_on_arm"});
        break;
    case 5:   // SYSTEM: the region's rows set the AR8030's channels; no WiFi AP here
        drop(rows, {"wifi", "licence", "area", "country", "timezone"});
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const MenuRow& r) {
            return (r.id == "build" || r.id == "decoder") && r.value == "--";
        }), rows.end());
        break;
    case 6:
        info_tab(m, rows, v, host, now);
        break;
    default:
        break;
    }
    drop_bare_headings(rows);
}

}  // namespace fpvos_menu
