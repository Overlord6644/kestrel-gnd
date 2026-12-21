// The USB webcam's picture where the display controller cannot copy the
// screen for it (wyvern/uvc/uvc_out.hpp: gpu()): no writeback, or a frame size it
// cannot scale to. Drawn again on the GPU at the size the PC chose - the
// live picture from the decoder (imported, no copy) and the overlay as this
// frame drew it - then read back and handed to the webcam, which makes the
// JPEG on a thread of its own. Only while a PC reads it, at the rate it
// chose. The read-back waits for the GPU: this path costs the HUD's frame
// time (the writeback path costs it nothing).
#include "hud/osd_detail.hpp"
#include "wyvern/uvc/uvc_out.hpp"
#include "wyvern/uvc/uvc_proto.hpp"

#include <cstdio>

void OSD::capture_webcam(Frame& f) {
    UvcOut& cam = UvcOut::instance();
    if (!cam.gpu()) return;
    const UvcOut::Want want = cam.want();
    if (!want.on || want.w <= 0 || want.h <= 0) return;
    signal_render(prof::kWakeAnim);             // frames keep coming while it streams
    static uvc::Pacer pace;
    static uint64_t pace_gen = ~0ull;
    if (pace_gen != want.gen) {
        pace.set_interval(want.interval);
        pace_gen = want.gen;
    }
    if (!cam.room() || !pace.due(get_time_us())) return;
    const int w = want.w, h = want.h;
    // the overlay as drawn so far: rows from the bottom
    static bool said = false;
    if (!canvas_->snapshot(webcam_overlay_, f.screen_w, f.screen_h)) {
        if (!said) std::fprintf(stderr, "uvc: the overlay could not be copied\n");
        said = true;
        return;
    }
    static const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bool ok = canvas_->begin_layer(webcam_layer_, w, h);
    if (ok) {
        if (f.video_active && import_live_picture()) {
            // the decoder's picture, its top at the top (as draw_bg_video)
            const float v[] = {-1, -1, 0, 0, 1,   1, -1, 0, 1, 1,   -1, 1, 0, 0, 0,   1, 1, 0, 1, 0};
            canvas_->video_quad(live_ext_tex_, v, id, 0.0f);
        }
        const float o[] = {-1, -1, 0, 0, 0,   1, -1, 0, 1, 0,   -1, 1, 0, 0, 1,   1, 1, 0, 1, 1};
        canvas_->copy_quad(webcam_overlay_, o, id, 1.0f);
        webcam_px_.resize((size_t)w * h * 4);
        ok = canvas_->read_pixels(w, h, webcam_px_.data());
    }
    canvas_->end_layer(f.screen_w, f.screen_h);
    if (ok) cam.picture(webcam_px_, w, h);
    else if (!said) std::fprintf(stderr, "uvc: the picture could not be drawn or read\n"), said = true;
}
