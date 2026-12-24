#pragma once
// The VRX's screen as a USB webcam, fed MJPEG. The UVC function of the USB
// gadget (gnd/usb/uvc_function.sh in wyvern) is held and answered by uvcd
// (gnd/uvcd/uvcd.c there), which this hands its pictures over a local socket
// (wyvern/uvc/uvcd_proto.h). Any
// camera app on the PC shows the screen - video and HUD - with no capture
// card, no restream, no pcpilot.
//
// The PC picks a frame and a rate (its PROBE/COMMIT, answered by uvcd);
// want() says which, as uvcd tells it. The pictures come from one of two places:
//   - the display controller's copy of the screen, JPEG on the VEPU
//     (wyvern/screencam/screen_cam.cpp: display/writeback.hpp + hal/jpeg_encoder.hpp),
//     as Caddx's stock VRX Pro does it, at up to the screen's own rate;
//   - where that cannot be (no writeback, a size it cannot scale to), the
//     HUD's GPU draws the picture again and reads it back (gpu() set:
//     wyvern/hud/hud_webcam.cpp), compressed here on the CPU (libjpeg-turbo).
// room() says whether a picture now would be sent: none is made for a PC
// that is not reading.
//
// kestrel stopping, crashing or waiting for a screen no longer touches the
// PC's USB link: uvcd keeps holding the webcam and sends grey meanwhile.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

class UvcOut {
public:
    struct Want {
        bool on = false;                        // the PC streams
        int w = 0, h = 0;                       // the frame it chose
        uint32_t interval = 0;                  // its rate, 100 ns units
        uint64_t gen = 0;                       // changes with each of its choices
    };

    static UvcOut& instance();
    // Looks for uvcd's socket now and then, on a thread of its own: there
    // only where the webcam is in the gadget.
    void start();
    void stop();

    Want want() const;
    // Wait until want() is no longer gen, or ms pass.
    void wait_change(uint64_t gen, int ms);
    bool room() const { return room_.load(std::memory_order_relaxed); }

    // A JPEG of the frame asked, taken (swapped) by the webcam.
    void jpeg(std::vector<uint8_t>& j, int w, int h);

    // The GPU path: on when the display's copy cannot serve (screen_cam).
    void set_gpu(bool on) { gpu_.store(on, std::memory_order_relaxed); }
    bool gpu() const { return gpu_.load(std::memory_order_relaxed); }
    // RGBA, rows from the bottom, w x h, taken (swapped): compressed here.
    void picture(std::vector<uint8_t>& rgba, int w, int h);

private:
    UvcOut() = default;
    void run();
    void set_want(const Want& w);
    void wake();

    std::thread thread_;
    std::atomic<bool> stop_{false}, room_{false}, gpu_{false};
    int wake_ = -1;
    mutable std::mutex lock_;
    std::condition_variable changed_;
    Want want_;
    // the newest handed over, under lock_
    std::vector<uint8_t> jpeg_, rgba_;
    int jpeg_w_ = 0, jpeg_h_ = 0, rgba_w_ = 0, rgba_h_ = 0;
    bool jpeg_fresh_ = false, rgba_fresh_ = false;
};
