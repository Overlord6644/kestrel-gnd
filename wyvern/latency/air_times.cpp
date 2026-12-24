#include "wyvern/latency/air_times.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>

#include "base/ltrace.hpp"

namespace wyvern {

AirTimes& AirTimes::instance() {
    static AirTimes a;
    return a;
}

bool AirTimes::open(int port) {
    std::lock_guard<std::mutex> l(m_);
    if (fd_ >= 0) return true;
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // connected: only the relay's datagrams come in, and send() needs no address
    if (connect(fd, (sockaddr*)&to, sizeof to)) {
        close(fd);
        return false;
    }
    fd_ = fd;
    printf("latency: the camera's times from the relay on 127.0.0.1:%d\n", port);
    return true;
}

void AirTimes::tick(uint64_t now) {
    if (fd_ < 0 || now < next_sub_) return;
    next_sub_ = now + 2000000;
    uint8_t m[8];
    (void)!send(fd_, m, sc_subscribe(m, 1), MSG_DONTWAIT);
}

void AirTimes::put(const Frame& f) {
    // the same picture again (early, then normal): fill in, keep what it had
    for (auto& e : f_)
        if (e.ts == f.ts && (e.cap_us || e.rx_us)) {
            if (f.cap_us) e.cap_us = f.cap_us;
            if (f.ready_us) e.ready_us = f.ready_us;
            if (f.rx_us) e.rx_us = f.rx_us;
            if (f.sync_err_us >= 0) e.sync_err_us = f.sync_err_us;
            return;
        }
    f_[next_] = f;
    next_ = (next_ + 1) % kN;
}

void AirTimes::readable() {
    if (fd_ < 0) return;
    uint8_t m[600];
    for (int i = 0; i < 64; i++) {
        const ssize_t n = recv(fd_, m, sizeof m, MSG_DONTWAIT);
        if (n <= 0) return;
        const int type = sc_type(m, (int)n);
        if (type == SC_FRAME) {
            sc_frame f;
            if (sc_frame_read(m, (int)n, &f)) continue;
            Frame e;
            e.ts = f.rtp_ts;
            e.cap_us = f.capture_us;
            e.ready_us = f.ready_us;
            e.early = f.flags & SC_FLAG_PRE;
            if (f.flags & SC_FLAG_SENSOR) {
                exposure_ = f.exposure_us;
                exposure_at_ = ltrace::now_us();
            }
            heard_ += !e.early;
            early_ += e.early;
            std::lock_guard<std::mutex> l(m_);
            put(e);
        } else if (type == SC_VRX_TIMES) {
            sc_times t;
            if (sc_times_read(m, (int)n, &t)) continue;
            Frame e;
            e.ts = t.rtp_ts;
            e.rx_us = t.rx_us;
            e.sync_err_us = t.sync_err_us;
            std::lock_guard<std::mutex> l(m_);
            put(e);
        } else if (type == SC_REPORT) {
            sc_report r;
            if (sc_report_read(m, (int)n, &r) || r.source == SC_SRC_VRX) continue;
            std::lock_guard<std::mutex> l(m_);
            peer_ = r;
            peer_at_ = ltrace::now_us();
        }
    }
}

bool AirTimes::find(uint32_t ts, Frame& out) const {
    std::lock_guard<std::mutex> l(m_);
    for (const auto& e : f_)
        if (e.ts == ts && e.cap_us) {
            out = e;
            return true;
        }
    return false;
}

void AirTimes::report(const sc_report& r) {
    if (fd_ < 0) return;
    uint8_t m[SC_REPORT_LEN];
    (void)!send(fd_, m, sc_report_write(m, &r), MSG_DONTWAIT);
}

bool AirTimes::peer(sc_report& r, uint64_t& at) const {
    std::lock_guard<std::mutex> l(m_);
    r = peer_;
    at = peer_at_;
    return peer_at_ != 0;
}

}  // namespace wyvern
