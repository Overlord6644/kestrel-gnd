#include "wyvern/uvc/uvc_out.hpp"

#include "base/time_util.h"
#include "wyvern/uvc/uvc_proto.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usb/g_uvc.h>
#include <linux/usb/video.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <string>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#if KESTREL_TURBOJPEG
#include <turbojpeg.h>
#endif
#include <unistd.h>

static_assert(sizeof(uvc::Control) == sizeof(uvc_streaming_control), "the kernel's streaming control");

namespace {

constexpr int kQuality = 80;                    // the GPU path's JPEG (libjpeg-turbo)
constexpr int kBuffers = 4;
constexpr int kQueuedMax = 3;                   // queued at once: the latency, at most
constexpr uint64_t kRepeatUs = 100000;          // a still screen: the last picture again

const char* kFunctions = "/sys/kernel/config/usb_gadget/g1/functions";
// There while a PC watches the webcam: the VRX's dvr_share.sh takes the DVR
// back from the PC's USB disk then, and gives it back once it is gone.
const char* kWatchedFlag = "/tmp/wyvern/webcam_on";
void set_watched(bool on) {
    if (!on) { unlink(kWatchedFlag); return; }
    if (FILE* f = std::fopen(kWatchedFlag, "w")) std::fclose(f);
}

// The UVC function's directory in configfs, "" if the gadget has none.
std::string function_dir() {
    DIR* d = opendir(kFunctions);
    if (!d) return "";
    std::string out;
    while (dirent* e = readdir(d))
        if (!std::strncmp(e->d_name, "uvc.", 4)) { out = std::string(kFunctions) + "/" + e->d_name; break; }
    closedir(d);
    return out;
}

// The gadget's V4L2 node (driver g_uvc), -1 if there is none.
int open_node() {
    for (int i = 0; i < 16; i++) {
        const std::string p = "/dev/video" + std::to_string(i);
        const int fd = open(p.c_str(), O_RDWR | O_NONBLOCK);
        if (fd < 0) continue;
        v4l2_capability cap{};
        if (!ioctl(fd, VIDIOC_QUERYCAP, &cap) && !std::strcmp((const char*)cap.driver, "g_uvc")) return fd;
        close(fd);
    }
    return -1;
}

// One host's session on the node: its requests answered, the pictures queued.
struct Session {
    int fd = -1, control = 0, streaming = 1;
    bool bulk = false;
    uint32_t payload = 1024;                    // what the host is told a transfer carries
    std::vector<uvc::Frame> frames;
    uvc::Control probe{}, commit{};
    bool committed = false;                     // a COMMIT came, not yet acted on
    int expecting = 0;                          // the control a SET_CUR's data is for
    bool on = false;
    int on_w = 0, on_h = 0;                     // the frame the buffers are for
    struct Buf { void* p = nullptr; size_t n = 0; bool queued = false; };
    Buf bufs[kBuffers];
    int queued = 0;
    uint64_t sent_us = 0;
    uvc::Reader reader;
    unsigned sent = 0, back = 0;

    void respond(uvc_request_data& r) {
        if (ioctl(fd, UVCIOC_SEND_RESPONSE, &r) < 0)
            std::fprintf(stderr, "uvc: no response sent: %s\n", std::strerror(errno));
    }

    void setup(const usb_ctrlrequest& c) {
        uvc_request_data r{};
        r.length = -EL2HLT;                     // a stall, unless answered below
        const int intf = c.wIndex & 0xff, cs = c.wValue >> 8, len = c.wLength;
        if ((c.bRequestType & USB_TYPE_MASK) != USB_TYPE_CLASS ||
            (c.bRequestType & USB_RECIP_MASK) != USB_RECIP_INTERFACE) {
            respond(r);
            return;
        }
        if (intf == streaming && (cs == UVC_VS_PROBE_CONTROL || cs == UVC_VS_COMMIT_CONTROL)) {
            uvc::Control out{};
            const int n = std::min(len, (int)sizeof(uvc::Control));
            switch (c.bRequest) {
            case UVC_SET_CUR: expecting = cs; r.length = n; break;
            case UVC_GET_CUR: out = cs == UVC_VS_PROBE_CONTROL ? probe : commit; r.length = n; break;
            case UVC_GET_MIN: out = uvc::bound(frames, false, payload); r.length = n; break;
            case UVC_GET_MAX: out = uvc::bound(frames, true, payload); r.length = n; break;
            case UVC_GET_DEF: out = uvc::answer(frames, nullptr, payload); r.length = n; break;
            case UVC_GET_RES: r.length = n; break;
            case UVC_GET_LEN: r.data[0] = sizeof(uvc::Control); r.data[1] = 0; r.length = 2; break;
            case UVC_GET_INFO: r.data[0] = 3; r.length = 1; break;
            }
            if (c.bRequest != UVC_GET_LEN && c.bRequest != UVC_GET_INFO && r.length > 0)
                std::memcpy(r.data, &out, (size_t)n);
        } else if (intf == control && c.bRequest == UVC_GET_CUR && cs == UVC_VC_REQUEST_ERROR_CODE_CONTROL) {
            r.data[0] = 0x06;                   // invalid control: there are none
            r.length = 1;
        }
        respond(r);
    }

    void data(const uvc_request_data& d) {
        const int cs = expecting;
        expecting = 0;
        if (cs != UVC_VS_PROBE_CONTROL && cs != UVC_VS_COMMIT_CONTROL) return;
        uvc::Control asked{};
        std::memcpy(&asked, d.data, std::min((size_t)std::max(d.length, 0), sizeof(asked)));
        const uvc::Control a = uvc::answer(frames, &asked, payload);
        if (cs == UVC_VS_PROBE_CONTROL) probe = a;
        else { commit = a; committed = true; }
    }

    const uvc::Frame* frame() const { return uvc::find_frame(frames, commit.bFrameIndex); }

    bool set_format(const uvc::Frame& f) {
        v4l2_format fmt{};
        fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        fmt.fmt.pix.width = (unsigned)f.w;
        fmt.fmt.pix.height = (unsigned)f.h;
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
        fmt.fmt.pix.field = V4L2_FIELD_NONE;
        fmt.fmt.pix.sizeimage = f.max_buffer;
        if (ioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
            std::fprintf(stderr, "uvc: S_FMT: %s\n", std::strerror(errno));
            return false;
        }
        return true;
    }

    // The committed frame's buffers, the first picture queued before
    // STREAMON (bulk: the host reads as soon as it starts), then STREAMON.
    bool stream_on(const std::vector<uint8_t>& first, int first_w, int first_h) {
        const uvc::Frame* f = frame();
        if (!f || !set_format(*f)) return false;
        v4l2_requestbuffers rb{};
        rb.count = kBuffers;
        rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        rb.memory = V4L2_MEMORY_MMAP;
        if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
            std::fprintf(stderr, "uvc: REQBUFS: %s\n", std::strerror(errno));
            return false;
        }
        for (unsigned i = 0; i < rb.count && i < (unsigned)kBuffers; i++) {
            v4l2_buffer b{};
            b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = i;
            if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0) return false;
            void* p = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
            if (p == MAP_FAILED) return false;
            bufs[i] = {p, b.length, false};
        }
        on = true;
        on_w = f->w;
        on_h = f->h;
        queued = 0;
        sent_us = 0;
        reader.reset();
        if (first_w == on_w && first_h == on_h) send(first, 0);
        int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        if (ioctl(fd, VIDIOC_STREAMON, &type) < 0) {
            std::fprintf(stderr, "uvc: STREAMON: %s\n", std::strerror(errno));
            stream_off();
            return false;
        }
        return true;
    }

    void stream_off() {
        if (fd >= 0 && on) {
            int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            ioctl(fd, VIDIOC_STREAMOFF, &type);
        }
        for (auto& b : bufs) {
            if (b.p) munmap(b.p, b.n);
            b = Buf{};
        }
        if (fd >= 0) {
            v4l2_requestbuffers rb{};
            rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            rb.memory = V4L2_MEMORY_MMAP;
            ioctl(fd, VIDIOC_REQBUFS, &rb);
        }
        on = false;
        queued = 0;
    }

    // Buffers the host has taken.
    void reclaim(uint64_t now) {
        for (;;) {
            v4l2_buffer b{};
            b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            b.memory = V4L2_MEMORY_MMAP;
            if (ioctl(fd, VIDIOC_DQBUF, &b) < 0) break;
            if (b.index < (unsigned)kBuffers && bufs[b.index].queued) {
                bufs[b.index].queued = false;
                queued--;
                back++;
                reader.back(now, queued > 0);
            }
        }
    }

    bool free_buffer() const { return on && queued < kQueuedMax; }

    // The picture into a free buffer. False: none free, or the device gone.
    bool send(const std::vector<uint8_t>& jpeg, uint64_t now) {
        if (!free_buffer() || jpeg.empty()) return false;
        for (int i = 0; i < kBuffers; i++) {
            Buf& s = bufs[i];
            if (!s.p || s.queued || jpeg.size() > s.n) continue;
            std::memcpy(s.p, jpeg.data(), jpeg.size());
            v4l2_buffer b{};
            b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = (unsigned)i;
            b.bytesused = (unsigned)jpeg.size();
            if (ioctl(fd, VIDIOC_QBUF, &b) < 0) {
                std::fprintf(stderr, "uvc: QBUF: %s\n", std::strerror(errno));
                return false;
            }
            s.queued = true;
            queued++;
            sent++;
            sent_us = now;
            reader.sent(now);
            return true;
        }
        return false;
    }
};

}  // namespace

UvcOut& UvcOut::instance() {
    static UvcOut u;
    return u;
}

void UvcOut::start() {
    if (thread_.joinable()) return;
    stop_ = false;
    wake_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    thread_ = std::thread([this] { run(); });
}

void UvcOut::stop() {
    stop_ = true;
    wake();
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (wake_ >= 0) close(wake_);
    wake_ = -1;
}

void UvcOut::wake() {
    const uint64_t one = 1;
    if (wake_ >= 0) (void)!write(wake_, &one, sizeof(one));
}

UvcOut::Want UvcOut::want() const {
    std::lock_guard<std::mutex> hold(lock_);
    return want_;
}

void UvcOut::set_want(const Want& w) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (w.on == want_.on && w.w == want_.w && w.h == want_.h && w.interval == want_.interval) return;
        const uint64_t gen = want_.gen + 1;
        want_ = w;
        want_.gen = gen;
    }
    changed_.notify_all();
}

void UvcOut::wait_change(uint64_t gen, int ms) {
    std::unique_lock<std::mutex> hold(lock_);
    changed_.wait_for(hold, std::chrono::milliseconds(ms), [&] { return want_.gen != gen || stop_; });
}

void UvcOut::jpeg(std::vector<uint8_t>& j, int w, int h) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        jpeg_.swap(j);
        jpeg_w_ = w;
        jpeg_h_ = h;
        jpeg_fresh_ = true;
    }
    wake();
}

void UvcOut::picture(std::vector<uint8_t>& rgba, int w, int h) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        rgba_.swap(rgba);
        rgba_w_ = w;
        rgba_h_ = h;
        rgba_fresh_ = true;
    }
    wake();
}

void UvcOut::run() {
    pthread_setname_np(pthread_self(), "uvc-out");
    Session s;
    bool said_none = false;
    uint64_t look_at = 0, said_at = 0;
    std::vector<uint8_t> jpeg, rgba;            // the last sent; a GPU picture
    int jpeg_w = 0, jpeg_h = 0;
    unsigned made = 0;
    // RGBA pictures (the GPU's) to JPEG on the CPU: libjpeg-turbo, where the
    // build has it (without it only the encoder's JPEGs are sent).
#if KESTREL_TURBOJPEG
    tjhandle tj = tjInitCompress();
    unsigned char* out = nullptr;               // turbojpeg's, grown as it needs
    unsigned long out_size = 0;
    auto compress = [&](const uint8_t* px, int w, int h, bool bottom_up, std::vector<uint8_t>& to) {
        if (!tj || tjCompress2(tj, px, w, 0, h, TJPF_RGBA, &out, &out_size, TJSAMP_420, kQuality,
                               bottom_up ? TJFLAG_BOTTOMUP | TJFLAG_FASTDCT : 0))
            return false;
        to.assign(out, out + out_size);
        return true;
    };
#else
    auto compress = [](const uint8_t*, int, int, bool, std::vector<uint8_t>&) { return false; };
#endif
    // Black, until the first picture: something to show at once.
    auto black = [&](int w, int h) {
        jpeg.clear();
        if (w <= 0 || h <= 0) return;
        std::vector<uint8_t> px((size_t)w * h * 4, 0);
        if (compress(px.data(), w, h, false, jpeg)) {
            jpeg_w = w;
            jpeg_h = h;
        }
    };
    auto publish = [&] {
        Want w;
        const uvc::Frame* f = s.frame();
        w.on = s.on && f;
        if (w.on) {
            w.w = f->w;
            w.h = f->h;
            w.interval = s.commit.dwFrameInterval;
        }
        set_want(w);
    };
    auto start_stream = [&] {
        const uvc::Frame* f = s.frame();
        if (!f) return;
        if (jpeg_w != f->w || jpeg_h != f->h) black(f->w, f->h);
        if (s.stream_on(jpeg, jpeg_w, jpeg_h)) {
            set_watched(true);
            std::printf("uvc: the PC watches the screen: %dx%d at %u fps (%s)\n", f->w, f->h,
                        uvc::interval_hz(s.commit.dwFrameInterval), s.bulk ? "bulk" : "isochronous");
        }
        publish();
    };
    auto end_stream = [&] {
        const bool was = s.on;
        s.stream_off();
        if (was) set_watched(false);
        if (was) std::printf("uvc: the PC no longer watches the screen (%u pictures sent)\n", s.sent);
        publish();
    };
    auto close_node = [&] {
        end_stream();
        if (s.fd >= 0) close(s.fd);
        s = Session{};
    };
    while (!stop_) {
        uint64_t now = get_time_us();
        if (s.fd < 0) {
            if (now < look_at) { usleep(200000); continue; }
            look_at = now + 2000000;
            const std::string fn = function_dir();
            const int control = fn.empty() ? -1 : (int)uvc::detail::number(fn + "/control/bInterfaceNumber", (uint32_t)-1);
            const int stream_if = fn.empty() ? -1 : (int)uvc::detail::number(fn + "/streaming/bInterfaceNumber", (uint32_t)-1);
            std::vector<uvc::Frame> frames = fn.empty() ? std::vector<uvc::Frame>{} : uvc::read_frames(fn);
            if (control < 0 || stream_if < 0 || frames.empty()) {
                if (!said_none) std::printf("uvc: no webcam function in the USB gadget (yet)\n");
                said_none = true;
                continue;
            }
            s.fd = open_node();
            if (s.fd < 0) continue;
            s.control = control;
            s.streaming = stream_if;
            s.bulk = uvc::detail::number(fn + "/streaming_bulk", 0) == 1;
            s.payload = s.bulk ? uvc::kBulkPayload : uvc::detail::number(fn + "/streaming_maxpacket", 1024);
            s.frames = std::move(frames);
            s.probe = s.commit = uvc::answer(s.frames, nullptr, s.payload);
            for (int ev : {UVC_EVENT_CONNECT, UVC_EVENT_DISCONNECT, UVC_EVENT_SETUP, UVC_EVENT_DATA,
                           UVC_EVENT_STREAMON, UVC_EVENT_STREAMOFF}) {
                v4l2_event_subscription sub{};
                sub.type = (unsigned)ev;
                ioctl(s.fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
            }
            said_none = false;
            std::string list;
            for (const uvc::Frame& f : s.frames) {
                list += " " + std::to_string(f.w) + "x" + std::to_string(f.h) + "@";
                for (size_t i = 0; i < f.intervals.size(); i++)
                    list += (i ? "/" : "") + std::to_string(uvc::interval_hz(f.intervals[i]));
            }
            std::printf("uvc: webcam ready (interfaces %d/%d, %s, %u byte payloads):%s\n", control, stream_if,
                        s.bulk ? "bulk" : "isochronous", s.payload, list.c_str());
        }
        pollfd p[2] = {{s.fd, (short)(POLLPRI | (s.on ? POLLOUT : 0)), 0}, {wake_, POLLIN, 0}};
        if (poll(p, 2, 20) < 0 && errno != EINTR) { close_node(); continue; }
        if (p[1].revents & POLLIN) { uint64_t n; (void)!read(wake_, &n, sizeof(n)); }
        if ((p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) && !(p[0].revents & POLLPRI)) {
            close_node();                       // the gadget unbound (the PC gone, the gadget rebuilt)
            continue;
        }
        if (p[0].revents & POLLPRI) {
            v4l2_event ev{};
            while (!ioctl(s.fd, VIDIOC_DQEVENT, &ev)) {
                auto* ue = reinterpret_cast<uvc_event*>(&ev.u.data);
                switch (ev.type) {
                case UVC_EVENT_SETUP: s.setup(ue->req); break;
                case UVC_EVENT_DATA: s.data(ue->data); break;
                case UVC_EVENT_STREAMON:
                    // isochronous: the host's alternate setting 1. Bulk: its
                    // second SET_INTERFACE - the stream may already run
                    // (its COMMIT, below).
                    if (!s.on) start_stream();
                    break;
                case UVC_EVENT_STREAMOFF:
                case UVC_EVENT_DISCONNECT:
                    end_stream();
                    break;
                default: break;
                }
                ev = v4l2_event{};
            }
        }
        if (s.committed) {
            s.committed = false;
            // Bulk has no alternate setting: f_uvc.c starts the stream on the
            // second SET_INTERFACE and never stops it, so a host opening the
            // camera again sends only its COMMIT. Started (or restarted at
            // another frame) here. Isochronous: STREAMON comes with alt 1.
            const uvc::Frame* f = s.frame();
            if (s.bulk && f && (!s.on || f->w != s.on_w || f->h != s.on_h)) {
                if (s.on) s.stream_off();
                start_stream();
            } else {
                publish();                      // a new rate
            }
        }
        if (!s.on) {
            room_ = false;
            continue;
        }
        now = get_time_us();
        s.reclaim(now);
        // What was handed over: a JPEG, or a GPU picture to compress.
        bool fresh = false;
        int rw = 0, rh = 0;
        bool got_rgba = false;
        {
            std::lock_guard<std::mutex> hold(lock_);
            if (jpeg_fresh_) {
                if (jpeg_w_ == s.on_w && jpeg_h_ == s.on_h) {
                    jpeg.swap(jpeg_);
                    jpeg_w = jpeg_w_;
                    jpeg_h = jpeg_h_;
                    fresh = true;
                }
                jpeg_fresh_ = false;
            }
            if (rgba_fresh_) {
                rgba.swap(rgba_);
                rw = rgba_w_;
                rh = rgba_h_;
                rgba_fresh_ = false;
                got_rgba = true;
            }
        }
        if (got_rgba && !fresh && rw == s.on_w && rh == s.on_h && rgba.size() == (size_t)rw * rh * 4) {
            if (compress(rgba.data(), rw, rh, true, jpeg)) {
                jpeg_w = rw;
                jpeg_h = rh;
                fresh = true;
            }
        }
        if (fresh) made++;
        if (fresh || now - s.sent_us >= kRepeatUs) s.send(jpeg, now);
        room_ = s.free_buffer() && s.reader.reading(now);
        if (now >= said_at) {
            if (said_at)
                std::printf("uvc: 5 s: %u pictures made, %u sent, %u taken by the PC, last %zu kB%s\n", made, s.sent,
                            s.back, jpeg.size() / 1024, s.reader.reading(now) ? "" : " (the PC reads nothing)");
            said_at = now + 5000000;
            made = s.sent = s.back = 0;
        }
    }
    close_node();
#if KESTREL_TURBOJPEG
    if (out) tjFree(out);
    if (tj) tjDestroy(tj);
#endif
}
