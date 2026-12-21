#include "radio/rtp_link.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "base/ltrace.hpp"
#include "radio/model.hpp"

namespace radio {

static constexpr uint64_t kLostUs = 400000;   // no video this long: the link is down

using ltrace::now_us;

RtpLink::RtpLink(Model& model, VideoCodec codec, std::shared_ptr<Vdec> vdec, std::atomic<bool>* stop, int port)
    : model_(model), stop_(stop), port_(port),
      out_("rtp", codec, vdec, vdec != nullptr, false, model, *this),
      depay_([this](const RtpDepay::Nal& n) { nal(n); }) {}

void RtpLink::nal(const RtpDepay::Nal& n) {
    if (!have_ts_ || n.ts != ts_) {
        const uint32_t step = n.ts - ts_;
        if (have_ts_ && step > 300 && step < 90000) fps_ = (90000 + step / 2) / step;
        have_ts_ = true;
        ts_ = n.ts;
        pic_++;
        pics_++;
        slice_ = 0;
    }
    if (n.data[0] & 0x80) return;
    const bool slice = ((n.data[0] >> 1) & 0x3f) <= 31;
    hdr_.hseq = pic_;
    hdr_.idx = slice ? slice_++ : -1;
    hdr_.last = hdr_.ends = slice && n.last;
    hdr_.fps = fps_;
    bytes_ += n.len;
    last_video_us_ = n.recv_us;
    out_.nal(n.data, n.len, n.recv_us, hdr_);
}

void RtpLink::picture_start(uint64_t, VideoOut::PictureTiming& t) { t.air_unknown = true; }
void RtpLink::picture_done(const VideoOut::PictureDone&) {}

bool RtpLink::ask_keyframe(const char* why) {
    const uint64_t now = now_us();
    if (asked_us_ && now - asked_us_ < 1500000) return false;
    asked_us_ = now;
    if (why) printf("rtp: %s\n", why);
    return true;
}

void RtpLink::second(uint64_t now) {
    const float s = (now - second_us_) / 1e6f;
    if (second_us_) {
        model_.video_bandwidth(bytes_ * 8 / s / 1e6f);
        if (pics_ || depay_.lost() != log_lost_)
            printf("rtp: %.1f Mbit/s, %.0f pictures/s, packets lost %llu, late %llu, slices broken %llu\n",
                   bytes_ * 8 / s / 1e6f, pics_ / s, (unsigned long long)(depay_.lost() - log_lost_),
                   (unsigned long long)depay_.late(), (unsigned long long)depay_.broken_nals());
    }
    log_lost_ = depay_.lost();
    bytes_ = pics_ = 0;
    second_us_ = now;
}

void RtpLink::run() {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const int one = 1, rcvbuf = 4 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &rcvbuf, sizeof rcvbuf))
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port_);
    if (fd < 0 || bind(fd, (sockaddr*)&a, sizeof a)) {
        printf("rtp: cannot listen on UDP %d: %s\n", port_, strerror(errno));
        if (fd >= 0) close(fd);
        while (!*stop_) { model_.take_commands(*this); usleep(100000); }
        return;
    }
    printf("rtp: listening on UDP %d\n", port_);
    uint8_t buf[65536];
    while (!*stop_) {
        pollfd p{fd, POLLIN, 0};
        poll(&p, 1, 50);
        for (int i = 0; i < 256; i++) {
            const ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
            if (n <= 0) break;
            depay_.packet(buf, (size_t)n, now_us());
        }
        out_.end_of_read();
        model_.take_commands(*this);
        const uint64_t now = now_us();
        const bool up = last_video_us_ && now - last_video_us_ < kLostUs;
        if (up != up_) {
            up_ = up;
            printf("rtp: video %s\n", up ? "in" : "lost");
            if (!up) out_.drop_picture();
            gnd::LinkStats s;
            s.state = up ? gnd::kLinkUp : 0;
            s.active = up;
            s.last_update_ms = now / 1000;
            model_.link_stats(s);
        }
        if (now - second_us_ >= 1000000) second(now);
    }
    out_.drop_picture();
    close(fd);
}

}  // namespace radio
