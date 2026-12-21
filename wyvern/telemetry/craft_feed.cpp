#include "wyvern/telemetry/craft_feed.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "base/time_util.h"

namespace telemetry {

CraftFeed& CraftFeed::instance() {
    static CraftFeed feed;
    return feed;
}

bool CraftFeed::start(int port, std::function<void()> heard) {
    const int one = 1;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    fd_ = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd_ >= 0) setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (fd_ < 0 || bind(fd_, (sockaddr*)&a, sizeof(a))) {
        fprintf(stderr, "telemetry: port %d: %s\n", port, strerror(errno));
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
        return false;
    }
    heard_ = std::move(heard);
    thread_ = std::thread([this] { run(); });
    printf("telemetry: MAVLink on UDP %d\n", port);
    return true;
}

void CraftFeed::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
}

void CraftFeed::tap(std::function<void(const uint8_t*, int)> t) {
    std::lock_guard<std::mutex> lock(mutex_);
    tap_ = std::move(t);
}

void CraftFeed::run() {
    uint8_t b[2048];
    while (!stop_) {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        const ssize_t n = recv(fd_, b, sizeof(b), MSG_DONTWAIT);
        if (n <= 0) continue;
        feed(b, (int)n);
        std::function<void(const uint8_t*, int)> t;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            t = tap_;
        }
        if (t) t(b, (int)n);
    }
}

void CraftFeed::feed(const uint8_t* p, int n) {
    bool tell;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        changed_ = false;
        mav_feed(&in_, p, n, [](void* ctx, const struct mav_frame* f) {
            auto* self = static_cast<CraftFeed*>(ctx);
            if (craft_view_frame(&self->view_, f, (int64_t)get_time_us())) self->changed_ = true;
        }, this);
        tell = changed_;
    }
    if (tell && heard_) heard_();
}

craft_view CraftFeed::get() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return view_;
}

void into_flight(const craft_view& v, uint64_t now_us, BfTelem& t) {
    const int64_t now = (int64_t)now_us;
    if (!view_fresh(v.heard_at, now)) return;
    auto own = [&](unsigned element) { t.osd_src &= ~element; };
    if (view_fresh(v.armed_at, now)) {
        t.arm = v.armed;
        own(BfTelem::kElArm);
    }
    if (view_fresh(v.battery_at, now) && v.volts > 0.5f) {
        t.have_pack_v = true;
        t.pack_v = v.volts;
        own(BfTelem::kElPackV);
        if (v.cells > 0) {
            t.have_cell_v = true;
            t.cell_v = v.volts / (float)v.cells;
            own(BfTelem::kElCellV);
        }
        t.have_amps = true;
        t.amps = v.amps;
        own(BfTelem::kElAmps);
        if (v.left >= 0) {
            t.have_batt_pct = true;
            t.batt_pct = v.left;
        }
    }
    if (view_fresh(v.altitude_at, now)) { t.have_alt = true; t.alt_m = v.altitude; }
    if (view_fresh(v.speed_at, now)) {
        t.have_speed = true;
        t.speed_kmh = v.speed * 3.6f;
        own(BfTelem::kElSpeed);
    }
    if (view_fresh(v.gps_at, now)) { t.have_gps = true; t.gps_fix = v.fix >= 3 ? 2 : v.fix == 2 ? 1 : 0; t.sats = v.sats; }
    if (view_fresh(v.position_at, now)) { t.have_pos = true; t.lat = v.lat / 1e7; t.lon = v.lon / 1e7; }
    float metres, degrees;
    if (craft_view_home(&v, now, &metres, &degrees)) {
        t.have_home = true;
        t.home_dist_m = (int)lroundf(metres);
        t.home_dir_deg = (int)lroundf(fmodf(degrees + (view_fresh(v.heading_at, now) ? v.heading : 0.0f) + 720.0f, 360.0f));
    }
    if (view_fresh(v.craft_at, now) && v.mode[0]) {
        t.have_mode = true;
        snprintf(t.mode, sizeof(t.mode), "%.*s", (int)sizeof(t.mode) - 1, v.mode);
        own(BfTelem::kElMode);
    }
    if (view_fresh(v.rc_at, now) && v.rc_signal >= 0) { t.have_rssi = true; t.rssi_pct = v.rc_signal; }
    if ((uint64_t)v.heard_at > t.stamp_us) t.stamp_us = (uint64_t)v.heard_at;
}

}  // namespace telemetry
