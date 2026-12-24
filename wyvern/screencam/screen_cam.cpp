#include "wyvern/screencam/screen_cam.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <pthread.h>
#include <unistd.h>
#include <vector>

#include "base/time_util.h"
#include "display/decoded_tee.hpp"
#include "display/display.hpp"
#include "hal/jpeg_encoder.hpp"
#include "hal/webcam_composer.hpp"
#include "wyvern/latency/jpeg_stamp.h"
#include "wyvern/uvc/uvc_out.hpp"
#include "wyvern/uvc/uvc_proto.hpp"

namespace screencam {

namespace {
constexpr int kQuality = 70;                    // the VEPU's JPEG: ~25 ms at 1080p, room for 30 fps
constexpr int kBuffers = 3;                     // writeback: one written, one encoded, one spare
constexpr uint64_t kRetryUs = 10000000;         // after a refusal, the other paths for 10 s
constexpr uint64_t kVideoGoneUs = 500000;       // no decoded picture for this long: no video
}

ScreenCam& ScreenCam::instance() {
    static ScreenCam c;
    return c;
}

void ScreenCam::start(std::shared_ptr<display::Display> dev, std::unique_ptr<hal::JpegEncoder> jpeg,
                      std::vector<std::unique_ptr<hal::WebcamComposer>> composers) {
    if (thread_.joinable()) return;
    dev_ = std::move(dev);
    jpeg_ = std::move(jpeg);
    composers_.clear();
    for (auto& c : composers)
        if (c) composers_.push_back(std::move(c));
    stop_ = false;
    thread_ = std::thread([this] { run(); });
}

void ScreenCam::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    composers_.clear();
    jpeg_.reset();
    dev_.reset();
}

namespace {

// The Decoded path in two stages, as two pieces of hardware: RGA composes a
// picture while the VEPU makes an earlier one a JPEG - so the rate is the
// slower one's, not the two added. One composer a slot, each with its
// buffers: one composed into, one encoded, one spare for the times one
// stage is slow (kSlots).
class Pipeline {
public:
    Pipeline(const std::vector<std::unique_ptr<hal::WebcamComposer>>& c, hal::JpegEncoder* jpeg)
        : jpeg_(jpeg), slot_(c.size()) {
        for (size_t i = 0; i < c.size(); i++) slot_[i].composer = c[i].get();
        thread_ = std::thread([this] { encode_loop(); });
    }
    ~Pipeline() {
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }

    // A slot to compose into (null: both are waiting for the VEPU).
    int free_slot() {
        std::lock_guard<std::mutex> lk(m_);
        for (size_t i = 0; i < slot_.size(); i++)
            if (slot_[i].state == Free) return (int)i;
        return -1;
    }
    hal::WebcamComposer* composer(int i) { return slot_[i].composer; }
    // Composed: to the VEPU. cap_us: the capture of the video picture in it,
    // our clock (0: not known); the JPEG then carries its times (jpeg_stamp.h).
    void composed(int i, const hal::Nv12Dmabuf& in, uint64_t cap_us = 0) {
        {
            std::lock_guard<std::mutex> lk(m_);
            slot_[i].in = in;
            slot_[i].cap_us = cap_us;
            slot_[i].composed_us = get_time_us();
            slot_[i].state = Full;
            slot_[i].order = ++order_;
        }
        cv_.notify_all();
    }
    // Until nothing is waiting for or in the VEPU.
    void drain() {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait(lk, [this] {
            for (const Slot& s : slot_)
                if (s.state != Free) return false;
            return true;
        });
    }
    // The counters since the last call.
    void take_counts(unsigned* encoded, unsigned* failed, uint64_t* enc_us, int* w, int* h) {
        std::lock_guard<std::mutex> lk(m_);
        *encoded = encoded_; *failed = failed_; *enc_us = enc_us_; *w = last_w_; *h = last_h_;
        encoded_ = failed_ = 0;
        enc_us_ = 0;
    }

private:
    enum State { Free, Full, Encoding };
    struct Slot {
        hal::WebcamComposer* composer = nullptr;
        hal::Nv12Dmabuf in;
        State state = Free;
        uint64_t order = 0;
        uint64_t cap_us = 0, composed_us = 0;
    };
    void encode_loop() {
        pthread_setname_np(pthread_self(), "webcam-jpeg");
        std::vector<uint8_t> out;
        for (;;) {
            int i = -1;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] {
                    if (stop_) return true;
                    for (const Slot& s : slot_)
                        if (s.state == Full) return true;
                    return false;
                });
                if (stop_) return;
                // the oldest first
                for (int k = 0; k < (int)slot_.size(); k++)
                    if (slot_[k].state == Full && (i < 0 || slot_[k].order < slot_[i].order)) i = k;
                slot_[i].state = Encoding;
            }
            const uint64_t t0 = get_time_us();
            const hal::Nv12Dmabuf in = slot_[i].in;
            const uint64_t cap_us = slot_[i].cap_us, composed_us = slot_[i].composed_us;
            const bool ok = jpeg_->encode(in, kQuality, out);
            const uint64_t t1 = get_time_us();
            // its times, for the PC's latency figure: right after the SOI
            if (ok && cap_us && out.size() > 2 && out[0] == 0xff && out[1] == 0xd8) {
                jpeg_stamp s{++stamp_seq_, cap_us, composed_us, t1};
                uint8_t seg[JPEG_STAMP_LEN];
                jpeg_stamp_make(seg, &s);
                out.insert(out.begin() + 2, seg, seg + JPEG_STAMP_LEN);
            }
            if (ok) UvcOut::instance().jpeg(out, in.w, in.h);
            {
                std::lock_guard<std::mutex> lk(m_);
                slot_[i].state = Free;
                if (ok) { encoded_++; enc_us_ += t1 - t0; last_w_ = in.w; last_h_ = in.h; }
                else failed_++;
            }
            cv_.notify_all();
        }
    }
    hal::JpegEncoder* jpeg_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Slot> slot_;
    uint64_t order_ = 0;
    uint32_t stamp_seq_ = 0;     // the JPEGs stamped (jpeg_stamp.h), encode thread only
    bool stop_ = false;
    unsigned encoded_ = 0, failed_ = 0;
    uint64_t enc_us_ = 0;
    int last_w_ = 0, last_h_ = 0;
    std::thread thread_;
};

}  // namespace

void ScreenCam::run() {
    pthread_setname_np(pthread_self(), "screen-cam");
    UvcOut& cam = UvcOut::instance();
    DecodedTee& tee = DecodedTee::instance();
    display::Writeback* wb = dev_ ? dev_->writeback() : nullptr;
    const bool have_jpeg = jpeg_ != nullptr;
    const bool have_composer = composers_.size() >= 2 && have_jpeg;
    std::unique_ptr<Pipeline> pipe;
    uint64_t failed_until = 0, decoded_failed_until = 0, gen = ~0ull, said_at = 0, tee_seq = 0;
    uint64_t src_seq = 0, src_at = 0, sent_seq = 0;   // the stride's: pictures counted, the last sent
    double src_us = 0;                                 // the video's picture period, averaged
    int pipe_w = 0, pipe_h = 0, pipe_sw = 0, pipe_sh = 0;
    uint64_t period_us = 33333, due_us = 0;   // the Decoded path's pace (the PC's rate)
    uvc::Pacer pace;
    std::vector<uint8_t> out;
    unsigned encoded = 0, failed = 0, composed = 0, comp_failed = 0, skipped = 0;
    uint64_t enc_us = 0, comp_us = 0;
    Source was = Source::None;
    auto stop_wb = [&] {
        if (wb && wb->running()) {
            wb->stop();
            if (jpeg_) jpeg_->forget_buffers();  // their fds may name other memory next time
        }
    };
    // The Decoded path down: the VEPU done, the composers' buffers freed.
    auto stop_pipe = [&] {
        if (!pipe) return;
        pipe->drain();
        pipe.reset();
        for (auto& c : composers_) c->reset();
        if (jpeg_) jpeg_->forget_buffers();
        pipe_w = pipe_h = pipe_sw = pipe_sh = 0;
        composed = skipped = comp_failed = 0;   // the next 5 s line counts the new path only
        comp_us = 0;
        said_at = 0;
    };
    while (!stop_) {
        const UvcOut::Want want = cam.want();
        const uint64_t now = get_time_us();
        const display::Mode screen = dev_ ? dev_->mode() : display::Mode{};
        // Decoded pictures are kept for us only while the PC watches.
        tee.set_wanted(have_composer && want.on);
        const uint64_t last_pic = tee.last_us();
        const bool video = last_pic && now - last_pic < kVideoGoneUs;
        const Source src = pick_source(want.on, want.w, want.h,
                                       have_composer && video && now >= decoded_failed_until,
                                       wb != nullptr, have_jpeg, screen.w, screen.h, now, failed_until);
        if (src != was) {
            std::printf("screen-cam: %s\n",
                        src == Source::Decoded     ? "the decoded picture and the OSD, by RGA, JPEG on the VEPU"
                        : src == Source::Writeback ? "the display's copy, JPEG on the VEPU"
                        : src == Source::Gpu       ? "the GPU's picture, JPEG on the CPU"
                                                   : "idle");
            was = src;
            gen = ~0ull;   // the PC's choice taken again by the new path
        }
        cam.set_gpu(src == Source::Gpu);
        if (src != Source::Decoded) stop_pipe();
        if (src != Source::Writeback) stop_wb();

        if (src == Source::Decoded) {
            if (gen != want.gen) {
                gen = want.gen;
                period_us = want.interval ? want.interval / 10 : 33333;
                due_us = 0;
            }
            // A new frame size or screen: buffers made again for it.
            if (pipe && (pipe_w != want.w || pipe_h != want.h || pipe_sw != screen.w || pipe_sh != screen.h))
                stop_pipe();
            if (!pipe) {
                pipe.reset(new Pipeline(composers_, jpeg_.get()));
                pipe_w = want.w; pipe_h = want.h; pipe_sw = screen.w; pipe_sh = screen.h;
            }
            std::shared_ptr<DecodedUnit> du = tee.take(tee_seq, 50);
            if (!du) continue;                 // none yet: looked at again (video gone, PC's choice)
            const uint64_t t = get_time_us();
            // Every stride-th picture, counted (not timed): each one sent then
            // holds the same span of motion (90 fps -> every 3rd, 30 fps even).
            // Taken whenever the encoder was free, 90 fps gave gaps of 2 and 3
            // pictures in turn - steady arrivals, jerky motion. The rate: the
            // PC's, at most what the encoder keeps up with (1080p ~25 ms a JPEG).
            if (src_seq && tee_seq > src_seq && t > src_at) {
                const double per = (double)(t - src_at) / (double)(tee_seq - src_seq);
                src_us = src_us > 0 ? src_us * 0.9 + per * 0.1 : per;
            }
            src_seq = tee_seq; src_at = t;
            const uint64_t want_us = std::max<uint64_t>(period_us, want.h >= 1080 ? 33333 : 16667);
            const uint64_t every = src_us > 0 ? std::max<uint64_t>(1, (uint64_t)std::lround(want_us / src_us)) : 1;
            int slot = cam.room() ? pipe->free_slot() : -1;
            if (slot >= 0 && sent_seq && tee_seq < sent_seq + every && tee_seq + 8 > sent_seq) slot = -1;
            if (slot >= 0) sent_seq = tee_seq;
            if (slot < 0) {
                du.reset();
                tee.done();
                skipped++;
                continue;
            }
            ScreenPair p;
            dev_->webcam_screen(p);
            const uint64_t cap = du->slices ? du->slices->frame_cap_us : 0;
            p.video = du;
            uint32_t stride = 0;
            const int osd_fd = p.osd_fb ? dev_->osd_fb_dmabuf(p.osd_fb, &stride) : -1;
            hal::Nv12Dmabuf in;
            uint32_t us = 0;
            const bool ok = pipe->composer(slot)->compose(p, osd_fd, stride, screen.w, screen.h, want.w, want.h,
                                                          in, &us);
            // The picture back to the decoder, the OSD fb to the HUD.
            p.video.reset();
            du.reset();
            tee.done();
            dev_->webcam_osd_done();
            if (ok) {
                composed++;
                comp_us += us;
                pipe->composed(slot, in, cap);
            } else if (++comp_failed >= 5) {
                std::printf("screen-cam: RGA refused %u pictures: the other paths for a while\n", comp_failed);
                comp_failed = 0;
                decoded_failed_until = get_time_us() + kRetryUs;
            }
            if (t >= said_at) {
                unsigned n = 0, f = 0;
                uint64_t e = 0;
                int w = 0, h = 0;
                pipe->take_counts(&n, &f, &e, &w, &h);
                if (said_at && (composed || n))
                    std::printf("screen-cam: 5 s: %u composed (%.1f ms each), %u JPEGs %dx%d (%.1f ms each), "
                                "%u refused, %u left out (above the PC's rate), video %.1f fps\n",
                                composed, composed ? comp_us / 1000.0 / composed : 0.0, n, w, h,
                                n ? e / 1000.0 / n : 0.0, f, skipped, src_us > 0 ? 1e6 / src_us : 0.0);
                if (f >= 5 && !n) decoded_failed_until = get_time_us() + kRetryUs;
                said_at = t + 5000000;
                composed = skipped = 0;
                comp_us = 0;
            }
            continue;
        }

        if (src != Source::Writeback) {
            cam.wait_change(want.gen, src == Source::Gpu ? 200 : 1000);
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
    tee.set_wanted(false);
    stop_pipe();
    stop_wb();
    cam.set_gpu(false);
}

}  // namespace screencam
