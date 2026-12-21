#pragma once
// The USB webcam's pictures from the display controller's copy of the screen
// (display/writeback.hpp), made JPEGs on the VEPU (hal/jpeg_encoder.hpp) and
// handed to the webcam (wyvern/uvc/uvc_out.hpp) - the path Caddx's stock VRX Pro
// takes, at the rate the PC chose (up to the screen's own). Where it cannot
// serve - no writeback, no hardware JPEG, a frame size the VOP cannot scale
// to - it says so (UvcOut::set_gpu) and the HUD's GPU draws the picture.
//
// Its own thread, idle (no writeback, no encoder) while no PC reads.
#include <atomic>
#include <memory>
#include <thread>

#include "display/writeback.hpp"

namespace display { class Display; }
namespace hal { class JpegEncoder; }

namespace screencam {

enum class Source { None, Writeback, Gpu };

// Where the pictures for the frame the PC chose come from. failed_until_us:
// the writeback or the encoder refused lately - the GPU, until then.
inline Source pick_source(bool on, int w, int h, bool writeback, bool jpeg, int screen_w, int screen_h,
                          uint64_t now_us, uint64_t failed_until_us) {
    if (!on || w <= 0 || h <= 0) return Source::None;
    if (writeback && jpeg && now_us >= failed_until_us && display::writeback_fits(w, h, screen_w, screen_h))
        return Source::Writeback;
    return Source::Gpu;
}

class ScreenCam {
public:
    static ScreenCam& instance();
    void start(std::shared_ptr<display::Display> dev, std::unique_ptr<hal::JpegEncoder> jpeg);
    void stop();

private:
    void run();
    std::shared_ptr<display::Display> dev_;
    std::unique_ptr<hal::JpegEncoder> jpeg_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

}  // namespace screencam
