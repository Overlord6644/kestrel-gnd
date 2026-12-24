#pragma once
// The USB webcam's pictures, made JPEGs on the VEPU (hal/jpeg_encoder.hpp) and
// handed to the webcam (wyvern/uvc/uvc_out.hpp), from the first of these that
// can serve:
//   Decoded    each decoded picture as the renderer gets it
//              (display/decoded_tee.hpp), the OSD the screen shows blended over
//              it and scaled to the frame the PC chose, with RGA
//              (hal/webcam_composer.hpp) - the path Caddx's stock VRX Pro
//              takes. At the camera's rate (up to the PC's), whatever the
//              screen's, and the screen's own latency untouched. While video
//              comes.
//   Writeback  the display controller's copy of the screen
//              (display/writeback.hpp): 1080 or 540 rows only, one per refresh
//              at most, and each capture holds up the screen's next commit.
//   Gpu        otherwise (UvcOut::set_gpu): the HUD's GPU draws the picture,
//              compressed on the CPU (slow: ~12 a second at 720p).
//
// Its own thread, idle (no writeback, no encoder) while no PC reads.
#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "display/writeback.hpp"

namespace display { class Display; }
namespace hal { class JpegEncoder; class WebcamComposer; }

namespace screencam {

enum class Source { None, Decoded, Writeback, Gpu };

// Where the pictures for the frame the PC chose come from. decoded: the
// composer is there, video comes and it did not fail lately. failed_until_us:
// the writeback or the encoder refused lately - the GPU, until then.
inline Source pick_source(bool on, int w, int h, bool decoded, bool writeback, bool jpeg, int screen_w,
                          int screen_h, uint64_t now_us, uint64_t failed_until_us) {
    if (!on || w <= 0 || h <= 0) return Source::None;
    if (decoded && jpeg && screen_w > 0 && screen_h > 0 && !(w & 1) && !(h & 1) && w <= 1920 && h <= 1080)
        return Source::Decoded;
    if (writeback && jpeg && now_us >= failed_until_us && display::writeback_fits(w, h, screen_w, screen_h))
        return Source::Writeback;
    return Source::Gpu;
}

class ScreenCam {
public:
    static ScreenCam& instance();
    void start(std::shared_ptr<display::Display> dev, std::unique_ptr<hal::JpegEncoder> jpeg,
               std::vector<std::unique_ptr<hal::WebcamComposer>> composers);
    void stop();

private:
    void run();
    std::shared_ptr<display::Display> dev_;
    std::unique_ptr<hal::JpegEncoder> jpeg_;
    // The Decoded path's, one a slot (screen_cam.cpp, Pipeline): at least two.
    std::vector<std::unique_ptr<hal::WebcamComposer>> composers_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

}  // namespace screencam
