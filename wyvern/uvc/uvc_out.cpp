#include "wyvern/uvc/uvc_out.hpp"

#include "base/time_util.h"
#include "wyvern/uvc/uvcd_proto.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#if KESTREL_TURBOJPEG
#include <turbojpeg.h>
#endif
#include <unistd.h>

namespace {

constexpr int kQuality = 80;                    // the GPU path's JPEG (libjpeg-turbo)

// uvcd's socket, -1 while it is not there (no webcam in the gadget, or uvcd
// not started yet): looked for again every second.
int connect_uvcd() {
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    const char* path = getenv("UVCD_SOCK") ? getenv("UVCD_SOCK") : UVCD_SOCK_DEFAULT;
    std::snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) < 0) {
        close(fd);
        return -1;
    }
    int big = 4 << 20;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
    return fd;
}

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
    int fd = -1;
    uint64_t look_at = 0, said_at = 0;
    unsigned made = 0, sent = 0;
    std::vector<uint8_t> jpeg, rgba;
    int jpeg_w = 0, jpeg_h = 0;
    Want w;
#if KESTREL_TURBOJPEG
    tjhandle tj = tjInitCompress();
    unsigned char* out = nullptr;               // turbojpeg's, grown as it needs
    unsigned long out_size = 0;
    auto compress = [&](const uint8_t* px, int cw, int ch, std::vector<uint8_t>& to) {
        if (!tj || tjCompress2(tj, px, cw, 0, ch, TJPF_RGBA, &out, &out_size, TJSAMP_420, kQuality,
                               TJFLAG_BOTTOMUP | TJFLAG_FASTDCT))
            return false;
        to.assign(out, out + out_size);
        return true;
    };
#else
    auto compress = [](const uint8_t*, int, int, std::vector<uint8_t>&) { return false; };
#endif
    auto drop = [&] {
        if (fd >= 0) close(fd);
        fd = -1;
        set_want(Want{});
        room_ = false;
    };
    while (!stop_) {
        uint64_t now = get_time_us();
        if (fd < 0) {
            if (now >= look_at) {
                look_at = now + 1000000;
                fd = connect_uvcd();
                if (fd >= 0) std::printf("uvc: connected to uvcd (it holds the webcam)\n");
            }
            if (fd < 0) {
                room_ = false;
                pollfd p{wake_, POLLIN, 0};
                poll(&p, 1, 200);
                if (p.revents & POLLIN) { uint64_t n; (void)!read(wake_, &n, sizeof(n)); }
                continue;
            }
        }
        pollfd p[2] = {{fd, (short)(POLLIN | (w.on ? POLLOUT : 0)), 0}, {wake_, POLLIN, 0}};
        if (poll(p, 2, 50) < 0 && errno != EINTR) { drop(); continue; }
        if (p[1].revents & POLLIN) { uint64_t n; (void)!read(wake_, &n, sizeof(n)); }
        if (p[0].revents & (POLLHUP | POLLERR)) {
            std::printf("uvc: uvcd gone\n");
            drop();
            continue;
        }
        if (p[0].revents & POLLIN) {
            uvcd_want m{};
            for (;;) {
                const ssize_t n = recv(fd, &m, sizeof(m), MSG_DONTWAIT);
                if (n < 0) break;
                if (n == 0) { drop(); break; }
                if (n != (ssize_t)sizeof(m) || m.magic != UVCD_WANT_MAGIC) continue;
                Want nw;
                nw.on = m.on != 0;
                nw.w = (int)m.w;
                nw.h = (int)m.h;
                nw.interval = m.interval;
                if (nw.on != w.on || nw.w != w.w || nw.h != w.h)
                    std::printf(nw.on ? "uvc: the PC watches: %dx%d\n" : "uvc: the PC no longer watches%.0d%.0d\n",
                                nw.w, nw.h);
                set_want(nw);
                w = want();
            }
            if (fd < 0) continue;
        }
        const bool writable = (p[0].revents & POLLOUT) != 0;
        room_ = w.on && writable;
        if (!w.on || !writable) continue;
        // What was handed over: a JPEG, or a GPU picture to compress.
        bool fresh = false, got_rgba = false;
        int rw = 0, rh = 0;
        {
            std::lock_guard<std::mutex> hold(lock_);
            if (jpeg_fresh_) {
                if (jpeg_w_ == w.w && jpeg_h_ == w.h) {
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
        if (got_rgba && !fresh && rw == w.w && rh == w.h && rgba.size() == (size_t)rw * rh * 4 &&
            compress(rgba.data(), rw, rh, jpeg)) {
            jpeg_w = rw;
            jpeg_h = rh;
            fresh = true;
        }
        if (fresh) {
            made++;
            uvcd_frame h{};
            h.magic = UVCD_FRAME_MAGIC;
            h.w = (uint32_t)jpeg_w;
            h.h = (uint32_t)jpeg_h;
            h.len = (uint32_t)jpeg.size();
            h.cap_us = 0;                       // the capture time: docs/LATENCY-DESIGN.md, stage 7
            iovec v[2] = {{&h, sizeof(h)}, {jpeg.data(), jpeg.size()}};
            msghdr mh{};
            mh.msg_iov = v;
            mh.msg_iovlen = 2;
            if (sendmsg(fd, &mh, MSG_DONTWAIT | MSG_NOSIGNAL) >= 0) sent++;
            else if (errno != EAGAIN && errno != EWOULDBLOCK) { std::printf("uvc: uvcd gone\n"); drop(); continue; }
        }
        now = get_time_us();
        if (now >= said_at) {
            if (said_at) std::printf("uvc: 5 s: %u pictures made, %u handed to uvcd, last %zu kB\n", made, sent,
                                     jpeg.size() / 1024);
            said_at = now + 5000000;
            made = sent = 0;
        }
    }
    drop();
#if KESTREL_TURBOJPEG
    if (out) tjFree(out);
    if (tj) tjDestroy(tj);
#endif
}
