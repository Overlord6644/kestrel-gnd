#pragma once
#include "ui/model.hpp"
#include "ui/link_warning.hpp"
#include "ui/hud_battery.hpp"
#include "ui/arena.hpp"

namespace kestrel_ui {
class Controller {
public:
    explicit Controller(Model& model) : model_(model) {}
    Model& model() { return model_; }
    const Model& model() const { return model_; }
    void tick(uint64_t now);
    void key(Key key, bool repeat = false);
    void open_menu();
    void set_scene(SceneMode scene);
    // The craft's arm state: 1 armed, 0 disarmed, -1 not known (no word from
    // the FC within 2 s).
    int arm_state(uint64_t now) const;
    bool armed(uint64_t now) const { return arm_state(now) == 1; }
    // True once after each arming tick() saw - a change from disarmed: the
    // first word after a start, or after the FC went quiet, is none.
    bool take_arming() { const bool a = armed_edge_; armed_edge_ = false; return a; }
    HudData hud_data(uint64_t now,bool recording_snapshot=false) const;
    // Where something else judges the link (the craft's telemetry), its word.
    int link_warning() const { return model_.backend.link_level >= 0 ? model_.backend.link_level : warning_.level(); }
    std::string recording_text(uint64_t now) const;
    // REC's running time ("0:12"), "" while not recording or with ALERTS >
    // Recording's SCREEN off.
    std::string recording_time(uint64_t now) const;
    std::function<void(const UiPreferences&)> save_preferences;
    std::function<std::string(const std::string&, int)> apply_receiver;
private:
    Model& model_;
    bool previous_ = false;
    uint64_t up_ = 0, down_ = 0;
    CellSag sag_;
    // The link's health, smoothed (ARENA's gauge strip and LINK figure).
    arena::QualityAverage quality_average_;
    float link_quality_ = 0;
    // ARENA's panels: what this receiver knows, in their words (hud_data.cpp).
    void arena_panels(HudData& data, uint64_t now) const;
    LinkWarning warning_{2000000, 3000000};
    uint64_t recording_since_ = 0, armed_since_ = 0;
    // The arm wipe (ui/canopy.hpp, as hud/hud_canopy.cpp runs it): the arm
    // state it last saw (-2 none yet: the first settles, no wipe), when it
    // changed, and the left blade's state word at rest and when it changed.
    int wipe_arm_ = -2;
    uint64_t wipe_since_ = 0;
    std::string state_shown_, state_old_;
    std::string left_state(uint64_t now) const;   // DISARMED, ARMED or the flight timer, "" unknown
    std::string recording_id_;
    bool was_recording_ = false, was_armed_ = false;
    int arm_seen_ = -1;          // the last arm state known (not -1)
    bool armed_edge_ = false;    // an arming not taken yet (take_arming)
    void cancel_edit();
    // A row that takes effect as it is stepped (MenuRow::live, or one of the
    // UI's own where MenuCaps::live_preferences), and applying it.
    bool live_row(const MenuRow& row) const;
    void apply_live();
};
} // namespace kestrel_ui
