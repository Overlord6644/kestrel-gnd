#include "wyvern/screencam/screen_cam.hpp"

#include <algorithm>
#include <cstdio>
#include <pthread.h>
#include <unistd.h>
#include <vector>

#include "base/time_util.h"
#include "display/display.hpp"
#include "hal/jpeg_encoder.hpp"
#include "wyvern/uvc/uvc_out.hpp"
#include "wyvern/uvc/uvc_proto.hpp"

namespace screencam {

namespace {
constexpr int kQuality = 80;                    // the VEPU's JPEG
constexpr int kBuffers = 3;                     // one written, one encoded, one spare
constexpr uint64_t kRetryUs = 10000000;         // after a refusal, the GPU for 10 s
}

ScreenCam& ScreenCam::instance() {
    static ScreenCam c;
    return c;
}

void ScreenCam::start(std::shared_ptr<display::Display> dev, std::unique_ptr<hal::JpegEncoder> jpeg) {
    if (thread_.joinable()) return;
    dev_ = std::move(dev);
    jpeg_ = std::move(jpeg);
    stop_ = false;
    thread_ = std::thread([this] { run(); });
}

void ScreenCam::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    jpeg_.reset();
    dev_.reset();
}

void ScreenCam::run() {
    pthread_setname_np(pthread_self(), "screen-cam");
    UvcOut& cam = UvcOut::instance();
    display::Writeback* wb = dev_ ? dev_->writeback() : nullptr;
    const bool have_jpeg = jpeg_ != nullptr;
    uint64_t failed_until = 0, gen = ~0ull, said_at = 0;
    uvc::Pacer pace;
    std::vector<uint8_t> out;
    unsigned encoded = 0, failed = 0;
    uint64_t enc_us = 0;
    Source was = Source::None;
    auto stop_wb = [&] {
        if (wb && wb->running()) {
            wb->stop();
            if (jpeg_) jpeg_->forget_buffers();  // their fds may name other memory next time
        }
    };
    while (!stop_) {
        const UvcOut::Want want = cam.want();
        const uint64_t now = get_time_us();
        const display::Mode screen = dev_ ? dev_->mode() : display::Mode{};
        const Source src = pick_source(want.on, want.w, want.h, wb != nullptr, have_jpeg, screen.w, screen.h, now,
                                       failed_until);
        if (src != was) {
            std::printf("screen-cam: %s\n", src == Source::Writeback ? "the display's copy, JPEG on the VEPU"
                                          : src == Source::Gpu ? "the GPU's picture, JPEG on the CPU" : "idle");
            was = src;
        }
        cam.set_gpu(src == Source::Gpu);
        if (src != Source::Writeback) {
            stop_wb();
            cam.wait_change(want.gen, src == Source::Gpu ? 500 : 1000);
            continue;
        }
        if (gen != want.gen) {
            gen = want.gen;
            pace.set_interval(want.interval);
            if (wb->running() && (wb->width() != want.w || wb->height() != want.h)) stop_wb();
        }
        if (!wb->running() && !wb->start(want.w, want.h, kBuffers)) {
            failed_until = now + kRetryUs;
            continue;
        }
        // Paced to the PC's rate, and only while it takes them.
        if (!cam.room()) { usleep(2000); continue; }
        if (!pace.due(now)) {
            const uint64_t wait = pace.next_us > now ? pace.next_us - now : 0;
            usleep((useconds_t)std::min<uint64_t>(wait, 20000));
            continue;
        }
        // A capture asked of the next commit (only now: it costs the live
        // picture, display/writeback.hpp), and the picture it makes.
        wb->arm();
        display::Writeback::Picture pic;
        if (!wb->take(pic, 100)) continue;     // nothing on screen changed: the webcam repeats
        hal::Nv12Dmabuf in;
        in.fd = pic.fd;
        in.size = pic.size;
        in.w = pic.w;
        in.h = pic.h;
        in.stride = pic.stride;
        in.ver_stride = pic.ver_stride;
        const uint64_t t0 = get_time_us();
        const bool ok = jpeg_->encode(in, kQuality, out);
        enc_us += get_time_us() - t0;
        wb->release(pic);
        if (ok) {
            encoded++;
            cam.jpeg(out, pic.w, pic.h);
        } else if (++failed >= 5) {
            std::printf("screen-cam: the VEPU refused %u pictures: the GPU's picture for a while\n", failed);
            failed = 0;
            failed_until = get_time_us() + kRetryUs;
        }
        if (now >= said_at) {
            if (said_at && encoded)
                std::printf("screen-cam: 5 s: %u JPEGs %dx%d, %.1f ms each\n", encoded, pic.w, pic.h,
                            enc_us / 1000.0 / encoded);
            said_at = now + 5000000;
            encoded = 0;
            enc_us = 0;
        }
    }
    stop_wb();
    cam.set_gpu(false);
}

}  // namespace screencam
