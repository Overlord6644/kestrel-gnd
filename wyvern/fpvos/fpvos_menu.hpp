#pragma once
// fpvOS's menu on this setup: an OpenIPC camera running wyvern-air, shown by
// the VRX (wyvern/hud/hud_fpvos.cpp) or by pcpilot (fpvos_ui.dll). The rows
// every receiver lists (ui/menu_rows.hpp) are the Ascent's and the VRX Pro's;
// here they are fitted to what this setup can do (Model::adjust_rows):
//  - rows that cannot work here go: the AR8030 radio's (Bind, VRX Radio
//    Firmware, Auto Standby), the Ascent's (WiFi AP, the region's, the
//    receiver's own battery, Trick Score), the card's (Gallery, USB Storage,
//    Format, When Signal Lost), SERIAL (no flight controller frame reaches
//    the ground: wyvern-air reads them on the camera)
//  - DVR > Recording and Record on Arm where the program records
//    (FUI_CAN_RECORD), VIDEO > Request Keyframe where it can ask for one
//    (FUI_CAN_KEYFRAME)
//  - VIDEO > AI Detection: the camera's detector (air_settings.hpp)
//  - HUD > Map, Map Range and Latency: fpvOS's own (fpvos::setting)
//  - INFO: what the camera says of itself (wyvern-air's WYVERN_AIR), the
//    flight controller's kind, and what the program knows (fui_info)
//  - RADIO: the link's readings; the channel can be chosen where the ground
//    unit offers it (mabur: air_settings.hpp), the rest is read only
// Nothing else here changes the link, the camera's mode, its UART or the flight
// controller.
#include "base/settings.hpp"
#include "ui/model.hpp"
extern "C" {
#include "wyvern/telemetry/craft_view.h"
}
#include <map>
#include <string>
#include <vector>

namespace fpvos_menu {

// What the program that shows the menu carries out (fpvos_ui.h's FUI_CAN_*
// bits, fui_host) and what only it knows (fui_info: "vrx_temp" in degrees C).
inline constexpr unsigned kCanRecord = 1, kCanKeyframe = 2;   // FUI_CAN_RECORD, FUI_CAN_KEYFRAME
struct Host {
    unsigned can = 0;
    std::map<std::string, std::string> info;
};

// The HUD rows only fpvOS has, as fpvos::setting keeps them.
struct Options {
    bool map = true;
    int map_range = 1;   // 0 CLOSE, 1 AUTO, 2 WIDE
    bool latency = true;
};
Options load(Settings& s);
void store(Settings& s, const Options& o);
// The ring's reach against its own (instruments::ring_metres): x0.5, x1, x2.
float map_scale(const Options& o);

// The rows' ids made here.
inline constexpr const char* kRecord = "record";
inline constexpr const char* kKeyframe = "keyframe";
inline constexpr const char* kMap = "fpvos_map";
inline constexpr const char* kMapRange = "fpvos_map_range";
inline constexpr const char* kLatency = "fpvos_latency";

// Sets one of Options' rows: false when id is none of them (or no such choice).
bool set_option(Options& o, const std::string& id, int value);

// What this setup's menu offers (the receiver's battery, SERIAL: none).
void caps(kestrel_ui::MenuCaps& m);
// The controls of the rows made here, into b.controls (cleared each frame by
// the caller). air: the camera is heard.
void controls(kestrel_ui::BackendState& b, const Host& host, const Options& o, bool air);
// Model::adjust_rows: the tab's rows fitted to this setup. v: the craft as
// last heard, now on its clock.
void adjust(const kestrel_ui::Model& m, int tab, std::vector<kestrel_ui::MenuRow>& rows, const craft_view& v,
            const Host& host, int64_t now);

}  // namespace fpvos_menu
