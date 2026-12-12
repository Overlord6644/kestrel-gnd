// What every HUD style shares: the shade behind it, the strip along the top
// (the clock) - which also settles whether there is an aircraft - and
// the edge glowing as the video link weakens.
#include "platform/supply.hpp"
#include "platform/temperature.hpp"
#include "hud/osd_detail.hpp"
#include "ui/canopy.hpp"
#include "telemetry/craft_feed.hpp"

void OSD::draw_shade(Frame& f) {
    auto& mvp_hud_c = f.mvp_hud_c;
    auto& frustum_h = f.frustum_h;
    auto& frustum_w = f.frustum_w;
    auto& bg_r = f.bg_r;
    auto& bg_g = f.bg_g;
    auto& bg_b = f.bg_b;
    // --- GLOBAL BACKGROUND SHADE ---
    // A large, extremely subtle hexagonal shade behind everything
    canvas_->set_transform(mvp_hud_c);
    canvas_->hex_panel(-frustum_w, -frustum_h, frustum_w * 2.0f, frustum_h * 2.0f, 0.5f, bg_r, bg_g, bg_b, false);
}

void OSD::draw_top_strip(Frame& f) {
    auto& mvp_top = f.mvp_top;
    auto& frustum_h = f.frustum_h;
    auto& s = f.s;
    auto& canopy_on = f.canopy_on;
    auto& legacy_panels = f.legacy_panels;
    auto& link_copy = f.link_copy;
    auto& video_active = f.video_active;
    // --- MENU RENDERING ---
    // --- TOP CENTRE: distance, clock, temperature ---
    // These three sit above the video rather than in the RF panel because they
    // are wanted at every detail level - including MINIMAL, where the panels
    // are gone entirely and the Betaflight OSD has the screen. Distance and
    // temperature are the two readings a pilot acts on in the air; the rest of
    // the RF panel is diagnostics.
    //
    // Laid out as one centred group so the clock does not shift as the strings
    // beside it change width.
    {
        float clk_scale    = 0.075f * s;
        float hud_margin_t = 0.02f;
        float clk_y        = frustum_h - hud_margin_t - clk_scale;
        float gap          = clk_scale * 0.55f;
        float icon_sz      = clk_scale;
        float icon_gap     = clk_scale * 0.35f;

        char clock_buf[16] = {0};
        if (prefs_.clock_when() != 0) {
            time_t     now_t = time(nullptr);
            struct tm  tm_now;
            if (localtime_r(&now_t, &tm_now)) {
                // In every receiver's words (ui/idle_screen.hpp): "09:11", "9:11 AM".
                snprintf(clock_buf, sizeof(clock_buf), "%s", kestrel_ui::clock_text(tm_now, prefs_.clock_24h()).c_str());
            }
        }

        // Temperature. VRX is this unit's SoC, from wherever its BSP says it
        // is (platform/temperature.hpp; the VRX Pro's RK3568 thermal zone);
        // VTX is the air unit's SoC from sky cmd 0x05 byte 1. Both go amber,
        // then red, at every receiver's thresholds (ui/canopy.hpp).
        static platform::TemperatureReader temperature(bsp::board());

        // This box's own supply voltage, from wherever its BSP says it is
        // (platform/supply.hpp; bsp/vrx_pro.cpp has where the VRX Pro's comes
        // from). It is NOT on the baseband, despite the AR8030 having an ADC -
        // that channel is an NTC thermistor stock uses to drive the fan.
        static platform::SupplyReader supply(bsp::board());
        uint64_t temp_now_ms = get_time_ms();
        // Each reader keeps to its own pace (once a second): not every frame.
        vrx_temp_md_ = temperature.millidegrees(temp_now_ms);
        if (vrx_temp_md_ != platform::TemperatureReader::none) vrx_temp_cached_ = vrx_temp_md_ / 1000.0f;
        const int supply_mv = supply.millivolts(temp_now_ms);
        const float vrx_volts = supply_mv > 0 ? supply_mv / 1000.0f : 0.0f;
        vrx_volts_cached_ = vrx_volts;
        // The strip is the IDLE state, not a permanent status bar. Distance
        // and both temperatures moved into the panels, where they sit beside
        // the thing they describe; what is left here says only that there is
        // nothing to fly yet. Once there is, the bar goes away entirely -
        // knowing the time is worth a line of the screen when nothing is
        // happening, and worth none of it when something is.
        static uint64_t last_conn_ms = 0;
        uint64_t strip_ms = get_time_ms();
        if (link_copy.state == 2) last_conn_ms = strip_ms;
        BfTelem strip_bf = msp_osd.get_telem();
        // Evidence that there is an aircraft, from three independent sources: a
        // radio status of 2, frames arriving, or a flight controller talking.
        // Any one of them is proof enough - the AR8030 does fail to reach state
        // 2 with video on screen, and gating on it alone flagged idle over a
        // HUD full of live readings.
        bool raw_aircraft = (last_conn_ms && strip_ms - last_conn_ms < 3000) ||
                            video_active ||
                            (strip_bf.stamp_us && get_time_us() - strip_bf.stamp_us < 3000000ULL);

        // The hold belongs on the way OUT, not on the way in.
        //
        // Holding the rising edge was worse than the flicker it guarded
        // against: for the length of the hold the link is genuinely back, so
        // video is flowing and the readings are live, but the HUD is still
        // calling itself idle - and then it tears the panels down and rebuilds
        // them on top of a picture that was already working. You watched the
        // OSD come alive and then reassemble itself.
        //
        // Debouncing the drop instead gets the same protection for free. A link
        // that blinks never leaves CONNECTED at all, so there is no rebuild to
        // suppress; only a drop long enough to be a real dropout reaches IDLE_2,
        // and coming back from that fires the rebuild on the first frame of
        // evidence, with nothing shown before it.
        uint64_t strip_us = get_time_us();
        if (raw_aircraft) {
            hud_raw_down_us_ = 0;
            if (!hud_connected_) {
                hud_connected_since_us_ = strip_us;
                connect_frames_ = video_frames_.load(std::memory_order_relaxed);
            }
            hud_connected_   = true;
        } else if (hud_connected_) {
            if (!hud_raw_down_us_) hud_raw_down_us_ = strip_us;
            if (strip_us - hud_raw_down_us_ >= kLinkDropHoldUs) hud_connected_ = false;
            // Nothing else need be driving repaints while the link is gone, and
            // the drop has to land on time.
            else signal_render(prof::kWakeAnim);
        }
        bool aircraft_here = hud_connected_;

        // IDLE ONLY (1) gives the line back to the video the moment there is
        // something to fly; ON (2) keeps the time on screen throughout. The
        // IDLE flag itself belongs to the state, not to the setting, so it
        // appears whenever there is no aircraft and never once there is - the
        // canopy's own IDLE label says the same thing at the same moment.
        // IDLE ONLY (1) gives the line back to the video the moment there is
        // something to fly; ON (2) keeps the time on screen throughout.
        //
        // The strip carries no IDLE word any more. Before the first link there
        // are no panels on screen, and an empty frame with a clock in it says
        // "nothing to fly" more plainly than a label does; after a dropout the
        // canopy's own IDLE sits on the right panel's rail, where it is next to
        // the readings it is qualifying. The word was only ever needed when it
        // was the sole indication, and it no longer is.
        const bool want_clock = clock_buf[0] && (prefs_.clock_when() == 2 || !aircraft_here);

        if (want_clock) {
            const float clk_w = canvas_->text_width(clock_buf, clk_scale);
            float x = -(icon_sz + icon_gap + clk_w) * 0.5f;
            canvas_->set_transform(mvp_top);
            canvas_->icon(clock_tex, x, clk_y, icon_sz, icon_sz, 1.0f, 1.0f, 1.0f);
            x += icon_sz + icon_gap;
            canvas_->text(clock_buf, x, clk_y, clk_scale, false, 1.0f, 1.0f, 1.0f);
        }

        // SYSTEM > FPS Counter, top right, as the AR9311s show it (ui/frame_rate.hpp).
        if (prefs_.fps_counter && !frame_rate_.text().empty()) {
            const char* rate = frame_rate_.text().c_str();
            const float fps_scale = clk_scale * 0.8f;
            canvas_->set_transform(mvp_top);
            canvas_->text(rate, f.frustum_w - hud_margin_t * 2.0f - canvas_->text_width(rate, fps_scale), clk_y,
                          fps_scale, false, 1.0f, 1.0f, 1.0f);
        }
    }
}

void OSD::draw_link_edge(Frame& f) {
    auto& mvp_c = f.mvp_c;
    auto& frustum_h = f.frustum_h;
    auto& frustum_w = f.frustum_w;
    auto& canopy = f.canopy;
    // Video link warning: rails along the picture's top and bottom edges glow
    // amber, then red, as the link degrades - where the eye already is, without reading anything.
    // Fades in fast and out slowly; red breathes so it cannot be mistaken
    // for a tint in the footage.
    {
        // The fade and red's breathing are canopy::edge_fade / edge_pulse,
        // which the Ascent's HUD draws too.
        uint64_t t = get_time_us();
        const float dt = link_edge_ts_ ? (float)(t - link_edge_ts_) / 1e6f : 0.0f;
        link_edge_ts_ = t;
        int worst = canopy.link_warn;
        // Where something else judges the link, it says so in the telemetry.
        const craft_view craft = telemetry::CraftFeed::instance().get();
        if (view_fresh(craft.link_at, (int64_t)t)) worst = craft.level <= 2 ? craft.level : 0;
        int lvl = prefs_.link_edge_warning ? worst : 0;
        if (lvl > 0) link_edge_shown_ = lvl;
        link_edge_a_ = canopy::edge_fade(link_edge_a_, lvl > 0 ? 1.0f : 0.0f, dt);

        if (link_edge_a_ > 0.001f) {
            float a = link_edge_a_;
            const float* c = canopy::alert_rgb(link_edge_shown_ >= 2 ? 2 : 1, nullptr);
            const float r = c[0], g = c[1], b = c[2];
            if (link_edge_shown_ >= 2) a *= canopy::edge_pulse(t);
            canvas_->set_transform(mvp_c);
            // 15% of the picture's height deep, at 75% strength.
            canvas_->rail_glow(frustum_w, frustum_h, 0.30f * frustum_h, 0.75f * a, r, g, b);
        }
        link_watch_ = canopy.link_up;
        // Fading in or out, or the red pulse: keep frames coming.
        if ((link_edge_a_ > 0.001f && link_edge_a_ < 0.999f) ||
            (link_edge_a_ > 0.001f && link_edge_shown_ >= 2))
            signal_render(prof::kWakeAnim);
    }
}
