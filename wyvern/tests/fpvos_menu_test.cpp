// fpvOS's menu on an OpenIPC camera (wyvern/fpvos/fpvos_menu.hpp): the rows
// that cannot work here gone, the program's rows only where it said it does
// them, fpvOS's own HUD rows stepped and kept, INFO and RADIO read from the
// camera's telemetry.
#include "ui/receiver_rows.hpp"
#include "wyvern/fpvos/fpvos_menu.hpp"
#include "wyvern/fpvos/air_settings.hpp"
extern "C" {
#include "wyvern/telemetry/messages.h"
}
#include "ui/controller.hpp"
#include "ui/menu_rows.hpp"

#include <cmath>
#include <memory>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>

using namespace kestrel_ui;

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } else std::printf("ok: %s\n", #c); } while (0)

namespace {
const MenuRow* row(const std::vector<MenuRow>& rows, const std::string& id) {
    for (const auto& r : rows) if (r.id == id) return &r;
    return nullptr;
}
int index_of(const std::vector<MenuRow>& rows, const std::string& id) {
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].id == id) return int(i);
    return -1;
}
std::string ids(const std::vector<MenuRow>& rows) {
    std::string s;
    for (const auto& r : rows) s += (s.empty() ? "" : ",") + r.id;
    return s;
}

// fpvos_ui.cpp's setup, without its screens.
struct Rig {
    Model model;
    Controller controller{model};
    fpvos_menu::Host host;
    fpvos_menu::Options options;
    craft_view craft{};
    std::vector<std::pair<std::string, int>> asked;
    explicit Rig(unsigned can = 0) {
        craft_view_init(&craft);
        host.can = can;
        MenuCaps& m = model.menu;
        m.live_preferences = true;
        m.hud.instruments = true;
        m.hud.styles = canopy_arena_styles();
        m.own_lists = true;
        m.radio.channel = m.radio.power = m.radio.max_bw = false;
        m.video.scene = false;
        m.video.max_exposure = true;
        fpvos_menu::caps(m);
        model.adjust_rows = [this](int tab, std::vector<MenuRow>& rows, uint64_t now) {
            fpvos_menu::adjust(model, tab, rows, craft, host, (int64_t)now);
        };
        controller.apply_receiver = [this](const std::string& id, int value) -> std::string {
            if (fpvos_menu::set_option(options, id, value)) return "";
            asked.push_back({id, value});
            return "done";
        };
    }
    std::vector<MenuRow> tab(int side, int t, uint64_t now, bool air) {
        model.backend.controls.clear();
        model.backend.vrx.connected = true;
        fpvos_menu::controls(model.backend, host, options, air);
        trick_controls(model.backend, 1, 0);   // fpvos_ui.cpp's tricks(): HUD > Trick Score AUTO
        if (!model.backend.trick_library)      // and its library, handed over at fui_open
            model.backend.trick_library = std::make_shared<std::vector<TrickLibraryMove>>(1);
        model.side = side;
        model.tab = t;
        return model.rows(now);
    }
};
}  // namespace

int main() {
    const uint64_t now = 100000000;

    {   // what goes on every host
        Rig r;
        r.model.backend.vrx.connected = true;
        r.model.side = 1;
        CHECK((r.model.side_tabs() == std::vector<int>{0, 1, 6}));   // no SERIAL
        r.model.backend.vrx.connected = false;
        CHECK((r.model.side_tabs() == std::vector<int>{1, 6}));
        r.model.side = 0;
        CHECK((r.model.side_tabs() == std::vector<int>{2, 3, 4, 8, 5}));

        auto hud = r.tab(0, 2, now, false);
        // the trick score on Betaflight (its IMU through wyvern-air), not on ArduPilot
        CHECK(!row(hud, "bf_osd") && row(hud, "trick_mode") && row(hud, "trick_library"));
        r.craft.ardupilot = 1;
        {
            auto ap = r.tab(0, 2, now, false);
            CHECK(!row(ap, "trick_mode") && !row(ap, "trick_library"));
        }
        r.craft.ardupilot = 0;
        const int ins = index_of(hud, "instruments");
        CHECK(ins >= 0 && index_of(hud, "fpvos_map") == ins + 1 && index_of(hud, "fpvos_map_range") == ins + 2 &&
              index_of(hud, "fpvos_latency") == ins + 3);
        CHECK(row(hud, "fpvos_map")->editable && row(hud, "fpvos_map")->live && row(hud, "fpvos_map")->value == "ON");
        CHECK(row(hud, "fpvos_map_range")->value == "AUTO" && row(hud, "fpvos_map_range")->options.size() == 3);
        CHECK(row(hud, "fpvos_latency")->value == "ON");
        std::printf("HUD: %s\n", ids(hud).c_str());

        auto dvr = r.tab(0, 4, now, false);
        CHECK(ids(dvr) == "dvr_source");   // no recording here: nothing to set
        auto alerts = r.tab(0, 8, now, false);
        CHECK(!row(alerts, "alert_receiver_battery") && !row(alerts, "battery") && !row(alerts, "voltage_offset") &&
              !row(alerts, "GROUND UNIT"));
        auto system = r.tab(0, 5, now, false);
        CHECK(!row(system, "wifi") && !row(system, "area") && !row(system, "country") && !row(system, "licence") &&
              !row(system, "WHERE YOU FLY") && !row(system, "build") && !row(system, "decoder") && row(system, "version"));
        std::printf("SYSTEM: %s\n", ids(system).c_str());
        auto video = r.tab(1, 0, now, true);
        CHECK(!row(video, "keyframe"));
        auto radio = r.tab(1, 1, now, true);
        CHECK(ids(radio) == "link_channel,link_mcs,link_power");
        CHECK(radio[1].value == "--" && !radio[1].editable && !radio[1].disabled);
    }

    {   // a VRX: it records and asks for keyframes
        Rig r(fpvos_menu::kCanRecord | fpvos_menu::kCanKeyframe);
        auto dvr = r.tab(0, 4, now, false);
        CHECK(ids(dvr) == "dvr_source,record,rec_on_arm");
        const MenuRow* rec = row(dvr, "record");
        CHECK(rec && rec->editable && !rec->live && rec->value == "OFF" && rec->options == (std::vector<std::string>{"OFF", "ON"}));
        r.model.backend.media.recording = true;
        CHECK(row(r.tab(0, 4, now, false), "record")->value == "ON");
        r.model.backend.media.recording = false;

        // Recording ON: stepped, then OK - only then asked of the program.
        r.tab(0, 4, now, false);
        r.model.menu_open = true;
        r.model.stage = MenuStage::Browse;
        r.model.selected = index_of(dvr, "record");
        r.controller.tick(now);
        r.controller.key(Key::Enter);
        r.controller.key(Key::Down);
        CHECK(r.asked.empty());
        r.controller.key(Key::Enter);
        CHECK(r.asked.size() == 1 && r.asked[0] == std::make_pair(std::string("record"), 1));

        auto video = r.tab(1, 0, now, false);
        const MenuRow* kf = row(video, "keyframe");
        CHECK(kf && kf->disabled && !kf->action);   // no camera heard
        video = r.tab(1, 0, now, true);
        kf = row(video, "keyframe");
        CHECK(kf && kf->action && !kf->disabled && video.back().id == "keyframe");
        r.model.stage = MenuStage::Browse;
        r.model.selected = index_of(video, "keyframe");
        r.controller.key(Key::Enter);
        CHECK(r.asked.size() == 2 && r.asked[1].first == "keyframe");
    }

    {   // VIDEO > AI Detection: from the camera's parameters, and back to it
        Rig r;
        AirSettings air;
        std::vector<struct mav_frame> sent;
        mav_in in{};
        air.send = [&](const uint8_t* f, int n) {
            mav_feed(&in, f, n, [](void* c, const struct mav_frame* m) { static_cast<std::vector<struct mav_frame>*>(c)->push_back(*m); }, &sent);
        };
        r.controller.apply_receiver = [&](const std::string& id, int value) -> std::string {
            return air.knows(id) ? air.apply(id, value) : "";
        };
        auto show = [&](bool there) {
            r.tab(1, 0, now, there);
            air.update(r.model.backend, there, now);
            return r.model.rows(now);
        };
        auto said = [&](float v) {
            struct mav_frame f{};
            f.checked = 1; f.id = MSG_PARAM_VALUE; f.comp = MAV_COMP_CAMERA_UNIT;
            std::memcpy(f.pay, &v, 4);
            std::memcpy(f.pay + 8, "AI_ON", 5);
            air.frame(f);
        };
        auto video = show(false);
        CHECK(row(video, "air_ai") && row(video, "air_ai")->disabled);
        CHECK(row(show(true), "air_ai")->disabled);          // it has not said yet
        said(1);
        r.controller.tick(now);                              // before the menu opens: without a link it leaves VIDEO
        video = show(true);
        const MenuRow* ai = row(video, "air_ai");
        CHECK(ai && !ai->disabled && ai->editable && !ai->live && ai->value == "ON" && ai->options.size() == 2);
        CHECK(index_of(video, "air_ai") == index_of(video, "Rotate") + 1);
        sent.clear();
        r.model.menu_open = true;
        r.model.stage = MenuStage::Browse;
        r.model.selected = index_of(video, "air_ai");
        r.controller.key(Key::Enter);
        r.controller.key(Key::Down);
        CHECK(sent.empty());                                 // OK first
        r.controller.key(Key::Enter);
        CHECK(sent.size() == 1 && sent[0].id == MSG_PARAM_SET && mav_f(sent[0].pay) == 0 &&
              !std::memcmp(sent[0].pay + 6, "AI_ON", 6));
        said(0);
        CHECK(row(show(true), "air_ai")->value == "OFF");
    }

    {   // RADIO > Channel: a choice only while the ground unit offers one
        Rig r;
        AirSettings air;
        std::vector<struct mav_frame> sent;
        mav_in in{};
        air.send = [&](const uint8_t* f, int n) {
            mav_feed(&in, f, n, [](void* c, const struct mav_frame* m) { static_cast<std::vector<struct mav_frame>*>(c)->push_back(*m); }, &sent);
        };
        r.controller.apply_receiver = [&](const std::string& id, int value) -> std::string {
            return air.knows(id) ? air.apply(id, value) : "";
        };
        auto show = [&](bool there, uint64_t at) {
            r.tab(1, 1, now, there);
            air.update(r.model.backend, there, at);
            return r.model.rows(now);
        };
        auto said = [&](const char* name, float v) {
            struct mav_frame f{};
            f.checked = 1; f.id = MSG_PARAM_VALUE; f.comp = MAV_COMP_VRX;
            std::memcpy(f.pay, &v, 4);
            std::memcpy(f.pay + 8, name, std::strlen(name));
            air.frame(f);
        };
        CHECK(row(show(true, now), "link_channel") && !row(show(true, now), "link_choice"));
        said("LNK_CHAN", 112); said("LNK_CH1", 144); said("LNK_CH2", 136); said("LNK_CH3", 112);
        r.controller.tick(now);
        CHECK(row(show(false, now), "link_choice")->disabled);
        auto radio = show(true, now);
        const MenuRow* ch = row(radio, "link_choice");
        CHECK(ch && !ch->disabled && ch->editable && !ch->live && ch->value == "112" && ch->options.size() == 3);
        CHECK(!row(radio, "link_channel") && row(radio, "link_mcs"));
        sent.clear();
        r.model.menu_open = true;
        r.model.stage = MenuStage::Browse;
        r.model.selected = index_of(radio, "link_choice");
        r.controller.key(Key::Enter);
        r.controller.key(Key::Up);
        CHECK(sent.empty());                                 // OK first
        r.controller.key(Key::Enter);
        CHECK(sent.size() == 1 && sent[0].id == MSG_PARAM_SET && sent[0].pay[5] == MAV_COMP_VRX &&
              mav_f(sent[0].pay) != 112 && !std::memcmp(sent[0].pay + 6, "LNK_CHAN", 9));
        CHECK(!row(show(true, now + 7000000), "link_choice"));   // the ground unit no longer says it
    }

    {   // HUD > Map, stepped: applied at once, and kept
        Rig r;
        auto hud = r.tab(0, 2, now, false);
        r.model.menu_open = true;
        r.model.stage = MenuStage::Browse;
        r.model.selected = index_of(hud, "fpvos_map");
        r.controller.tick(now);
        r.controller.key(Key::Enter);
        r.controller.key(Key::Down);
        CHECK(!r.options.map);
        r.controller.key(Key::Enter);
        r.model.backend.controls.clear();
        fpvos_menu::controls(r.model.backend, r.host, r.options, false);
        CHECK(row(r.model.rows(now), "fpvos_map")->value == "OFF");
        CHECK(fpvos_menu::set_option(r.options, "fpvos_map_range", 0) && fpvos_menu::map_scale(r.options) == 0.5f);
        CHECK(fpvos_menu::set_option(r.options, "fpvos_map_range", 2) && fpvos_menu::map_scale(r.options) == 2.0f);
        CHECK(!fpvos_menu::set_option(r.options, "fpvos_map_range", 3) && !fpvos_menu::set_option(r.options, "hud", 1));

        char path[] = "/tmp/fpvos_menu_testXXXXXX";
        const int fd = mkstemp(path);
        CHECK(fd >= 0);
        close(fd);
        {
            Settings s;
            s.load(path);
            fpvos_menu::Options o;
            o.map = false; o.map_range = 2; o.latency = false;
            fpvos_menu::store(s, o);
            s.flush();
        }
        Settings s;
        s.load(path);
        const auto back = fpvos_menu::load(s);
        CHECK(!back.map && back.map_range == 2 && !back.latency);
        unlink(path);
    }

    {   // INFO: the camera's readings, and the program's
        Rig r;
        r.model.version = "2026.10.beta2 (abc1234)";
        auto info = r.tab(1, 6, now, true);
        CHECK(row(info, "cam_temp")->value == "--" && row(info, "cam_mcs")->value == "--" && !row(info, "vrx_temp"));
        r.craft.air_at = (int64_t)now;
        r.craft.temperature = 71;
        r.craft.cpu = 37;
        r.craft.mcs = 5;
        r.craft.power = 14.0f;    // dBm: 25 mW
        r.craft.channel = 165;
        r.craft.kbps = 12500;
        r.craft.night = 0;
        r.craft.armed_at = (int64_t)now;
        r.craft.ardupilot = 1;
        r.craft.wing = 1;
        r.host.info["vrx_temp"] = "48";
        info = r.tab(1, 6, now, true);
        CHECK(row(info, "cam_temp")->value == "71 \xc2\xb0" "C");
        CHECK(row(info, "cam_cpu")->value == "37 %");
        CHECK(row(info, "cam_mcs")->value == "5");
        CHECK(row(info, "cam_power")->value == "25 mW (14 dBm)");
        CHECK(row(info, "cam_channel")->value == "165");
        CHECK(row(info, "cam_bitrate")->value == "12.5 Mbps");
        CHECK(row(info, "cam_night")->value == "OFF");
        CHECK(row(info, "fc_kind")->value == "ArduPilot (plane)");
        CHECK(row(info, "vrx_temp")->value == "48 \xc2\xb0" "C");
        CHECK(row(info, "ground_app")->value == "2026.10.beta2 (abc1234)");
        CHECK(info.front().heading && info.front().name == "CAMERA");
        std::printf("INFO: %s\n", ids(info).c_str());
        r.craft.air_at = (int64_t)now - 3000000;   // gone quiet: not shown as if live
        CHECK(row(r.tab(1, 6, now, true), "cam_temp")->value == "--");
        auto radio = r.tab(1, 1, now, true);
        CHECK(radio[0].value == "--" && radio[1].value == "--");
        r.craft.air_at = (int64_t)now;
        radio = r.tab(1, 1, now, true);
        CHECK(radio[0].value == "165" && radio[1].value == "5" && radio[2].value == "25 mW (14 dBm)");
    }

    {   // a receiver without the hook lists as it always did
        Model m;
        m.side = 0; m.tab = 4;
        const auto dvr = m.rows(now);
        CHECK(row(dvr, "format_card") && row(dvr, "usb_storage") && row(dvr, "gallery"));
        m.side = 1; m.backend.vrx.connected = true;
        CHECK((m.side_tabs() == std::vector<int>{0, 1, 7, 6}));
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
