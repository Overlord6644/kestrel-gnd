#pragma once
#include "ui/model.hpp"
#include "ui/link_warning.hpp"
#include "ui/hud_battery.hpp"
#include "ui/arena.hpp"
#include "ui/canopy.hpp"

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
    // The gallery (ui/gallery_strip): the card listed again (backend.recordings
    // changed) - the selection stays on what it was on; Back - the live picture.
    void gallery_listed();
    void close_gallery();
    // The craft's arm state: 1 armed, 0 disarmed, -1 not known (no word from
    // the FC within 2 s).
    int arm_state(uint64_t now) const;
    bool armed(uint64_t now) const { return arm_state(now) == 1; }
    // The arm state the HUD shows: the last one heard, fresh or not - through
    // a loss the canopy keeps it, dimmed, as the VRX Pro does (hud_canopy.cpp
    // draws the last MSP reading); -1 only before the FC said either.
    int shown_arm_state() const;
    // True once after each arming tick() saw - a change from disarmed: the
    // first word after a start, or after the FC went quiet, is none.
    bool take_arming() { const bool a = armed_edge_; armed_edge_ = false; return a; }
    HudData hud_data(uint64_t now,bool recording_snapshot=false) const;
    // The fast readings' hold (canopy::FigureHold); 0 none - for the flight replay's comparison.
    void set_figure_hold_us(uint64_t us) { figure_hold_.set_hold_us(us); }
    // Where something else judges the link (the craft's telemetry), its word.
    int link_warning() const { return model_.backend.link_level >= 0 ? model_.backend.link_level : warning_.level(); }
    std::string recording_text(uint64_t now) const;
    // REC's running time ("0:12"), "" while not recording or with ALERTS >
    // Recording's SCREEN off.
    std::string recording_time(uint64_t now) const;
    std::function<void(const UiPreferences&)> save_preferences;
    std::function<std::string(const std::string&, int)> apply_receiver;
private:
    // A key's time: the last tick's, so the rows a key moves through are the
    // ones last drawn, on the clock the receiver ticks with (a sim's own too).
    uint64_t ticked_us_ = 0;
    uint64_t key_now() const { return ticked_us_ ? ticked_us_ : monotonic_us(); }
    Model& model_;
    bool previous_ = false;
    uint64_t up_ = 0, down_ = 0;
    canopy::AircraftPresence aircraft_;   // link_visual's input, as the VRX Pro's
    uint64_t linked_us_ = 0;              // the radio last linked
    CellSag sag_;
    mutable canopy::FigureHold figure_hold_;   // hud_data's fast readings, at most 4 a second
    // The link's health, smoothed (ARENA's gauge strip and LINK figure).
    arena::QualityAverage quality_average_;
    float link_quality_ = 0;
    // The radio's readings as it last gave them on a link, for ARENA, which
    // keeps showing them after a loss as the VRX Pro's does (its link_copy);
    // BackendState::link clears them with the link.
    struct ArenaHeld {
        bool any = false, radio = false, standby = false;
        int mcs = -1, gains_cur = 0, gains_max = 0, bw_step = -1, freq_mhz = 0, air_power_mw = 0, air_live_dbm = 0;
        float snr = 0, fec_error = 0, rx_mbps = 0, quality = 0;
    } arena_held_;
    // Through a loss, as the VRX Pro (hud/osd_frame.cpp): the link counted up
    // until arena::kBadgeHoldUs after its last good status; and the video
    // active while on the picture with one in the last 1.5 s.
    bool link_held(uint64_t now) const {
        return model_.backend.vrx.link_valid(now) || (linked_us_ && now >= linked_us_ && now - linked_us_ < arena::kBadgeHoldUs);
    }
    bool video_active(uint64_t now) const;
    float video_mbps_ = 0;   // the video's rate as last measured on a link
    // ARENA's panels: what this receiver knows, in their words (hud_data.cpp).
    void arena_panels(HudData& data, uint64_t now) const;
    // No hold, as the VRX Pro's (hud/osd.hpp): the edge's own 0.6 s fade
    // (canopy::edge_fade) is the only lag once the link is better.
    LinkWarning warning_{0, 3000000};
    uint64_t recording_since_ = 0, armed_since_ = 0;
    // The arm wipe (ui/canopy.hpp, as hud/hud_canopy.cpp runs it): the arm
    // state it last saw (-2 none yet: the first settles, no wipe), when it
    // changed, and the left blade's state word at rest and when it changed.
    int wipe_arm_ = -2;
    uint64_t wipe_since_ = 0;
    uint64_t warn_since_ = 0;   // the pack warning's start (pack_warning_since)
    uint64_t heat_since_ = 0;   // the VTX heat warning's start (canopy::vtx_heat_since)
    std::string state_shown_, state_old_;
    std::string left_state(uint64_t now) const;   // DISARMED, ARMED or the flight timer, "" unknown
    std::string recording_id_;
    bool was_recording_ = false, was_armed_ = false;
    int arm_seen_ = -1;          // the last arm state known (not -1)
    bool armed_edge_ = false;    // an arming not taken yet (take_arming)
    void cancel_edit();
    void gallery_select(int tile);
    // A row that takes effect as it is stepped (MenuRow::live, or one of the
    // UI's own where MenuCaps::live_preferences), and applying it.
    bool live_row(const MenuRow& row) const;
    void apply_live();
};
} // namespace kestrel_ui
