#include "wyvern/instruments/ring_map.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sqlite3.h>

// static: dvr/thumbnails.cpp has stb_image too, in the same program on the VRX
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "third_party/stb/stb_image.h"

namespace {
constexpr double kPi = 3.14159265358979;
void tile_xy(double lat, double lon, int z, double& x, double& y) {
    const double n = std::ldexp(1.0, z);
    x = (lon + 180) / 360 * n;
    y = (1 - std::asinh(std::tan(lat * kPi / 180)) / kPi) / 2 * n;
}
int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

void RingPlace::uv(double lat, double lon, float east, float north, float& u, float& v) const {
    double x, y;
    tile_xy(lat, lon, z, x, y);
    u = (float)(((x - cx) * 256 + east / mpp) / RingMap::kSize + 0.5);
    v = (float)(((y - cy) * 256 - north / mpp) / RingMap::kSize + 0.5);
}

RingMap::~RingMap() {
    if (db_) sqlite3_close(db_);
}

bool RingMap::update(double lat, double lon, float metres) {
    const int64_t now = steady_ms();
    if (!db_) {
        // the pack may come later (copied from the PC): looked for every 10 s
        if (tried_ && now < retry_at_) return false;
        tried_ = true;
        retry_at_ = now + 10000;
        if (sqlite3_open_v2(pack_.c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
            error_ = "no map pack " + pack_;
            sqlite3_close(db_);
            db_ = nullptr;
            return false;
        }
        error_.clear();
    }
    const int z = metres > 300 ? 16 : 17;
    if (built_ && z == at_.z) {
        double x, y;
        tile_xy(lat, lon, at_.z, x, y);
        const double off = std::hypot(x - at_.cx, y - at_.cy) * 256 * at_.mpp;
        if (off + metres < kSize / 2 * at_.mpp * 0.95 &&               // still inside
            (missing_ == 0 || now < retry_at_))                        // nothing to look for
            return false;
    }
    retry_at_ = now + 3000;
    return build(lat, lon, z);
}

bool RingMap::build(double lat, double lon, int z) {
    RingPlace at;
    tile_xy(lat, lon, z, at.cx, at.cy);
    at.z = z;
    at.mpp = 156543.03 * std::cos(lat * kPi / 180) / std::ldexp(1.0, z);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "select tile_data from tiles where zoom_level=? and tile_column=? and tile_row=?", -1, &st, nullptr) != SQLITE_OK)
        return false;
    at_ = at;
    std::fill(px_.begin(), px_.end(), 0xff141a20u);
    missing_ = 0;
    const double half = kSize / 2.0 / 256;
    const int n = 1 << z;
    for (int tx = (int)std::floor(at.cx - half); tx <= (int)std::floor(at.cx + half); tx++)
        for (int ty = (int)std::floor(at.cy - half); ty <= (int)std::floor(at.cy + half); ty++) {
            sqlite3_reset(st);
            sqlite3_bind_int(st, 1, z);
            sqlite3_bind_int(st, 2, tx);
            sqlite3_bind_int(st, 3, n - 1 - ty);
            if (sqlite3_step(st) != SQLITE_ROW) { missing_++; continue; }
            int w, h, c;
            unsigned char* rgb = stbi_load_from_memory((const unsigned char*)sqlite3_column_blob(st, 0),
                                                       sqlite3_column_bytes(st, 0), &w, &h, &c, 3);
            if (!rgb) continue;
            const int ox = (int)std::lround((tx - at.cx) * 256 + kSize / 2.0), oy = (int)std::lround((ty - at.cy) * 256 + kSize / 2.0);
            for (int j = 0; j < h; j++) {
                const int y = oy + j * 256 / h;
                if (y < 0 || y >= kSize) continue;
                for (int i = 0; i < w; i++) {
                    const int x = ox + i * 256 / w;
                    if (x < 0 || x >= kSize) continue;
                    const unsigned char* p = rgb + 3 * ((size_t)j * w + i);
                    // darker and cooler than the paper map: it lies over the video
                    const uint32_t r = (uint32_t)(p[0] * 0.55), g = (uint32_t)(p[1] * 0.55 + 6), b = (uint32_t)(p[2] * 0.55 + 16);
                    px_[(size_t)y * kSize + x] = 0xff000000u | r << 16 | g << 8 | b;
                }
            }
            stbi_image_free(rgb);
        }
    sqlite3_finalize(st);
    built_ = true;
    return true;
}

RingLayer::RingLayer(std::string pack) : map_(std::move(pack)) {
    worker_ = std::thread([this] { work(); });
}

RingLayer::~RingLayer() {
    {
        std::lock_guard<std::mutex> hold(lock_);
        stop_ = true;
    }
    wake_.notify_one();
    worker_.join();
}

void RingLayer::work() {
    bool said = false;
    for (;;) {
        double lat, lon;
        float metres;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold, [this] { return stop_ || asked_; });
            if (stop_) return;
            asked_ = false;
            lat = lat_; lon = lon_; metres = metres_;
        }
        if (map_.update(lat, lon, metres)) {
            std::lock_guard<std::mutex> hold(lock_);
            done_ = map_.pixels();
            done_at_ = map_.place();
            fresh_ = true;
        } else if (!map_.error().empty() && !said) {
            std::fprintf(stderr, "ring map: %s\n", map_.error().c_str());
            said = true;
        }
    }
}

void RingLayer::prepare(render::Canvas& canvas, const craft_view& v, int64_t now_us, instruments::Look& look) {
    if (!view_fresh(v.position_at, now_us)) return;
    if (look.ring_m <= 0) look.ring_m = instruments::ring_metres(v, now_us);   // else the caller's (fpvOS's Map Range)
    const double lat = v.lat / 1e7, lon = v.lon / 1e7;
    {
        std::lock_guard<std::mutex> hold(lock_);
        lat_ = lat; lon_ = lon; metres_ = look.ring_m;
        asked_ = true;
        if (fresh_) {               // a new picture: onto the canvas, here
            if (image_) canvas.update_image(image_, RingMap::kSize, RingMap::kSize, done_.data());
            else image_ = canvas.make_image(RingMap::kSize, RingMap::kSize, done_.data());
            shown_at_ = done_at_;
            fresh_ = false;
        }
    }
    wake_.notify_one();
    if (!image_) return;
    float u0, v0, ue, vn;
    shown_at_.uv(lat, lon, 0, 0, u0, v0);
    shown_at_.uv(lat, lon, 100, 100, ue, vn);
    ref_ = {image_, u0, v0, (ue - u0) / 100, (vn - v0) / 100};
    look.map = &ref_;
}
