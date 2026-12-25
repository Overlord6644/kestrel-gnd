#pragma once
// The ring map's picture: the MBTiles pack's tiles around the craft, north up,
// darkened for the HUD, at the zoom the ring wants. Rebuilt only when the craft
// nears its edge or the zoom changes band, and every 3 s while tiles are
// missing (the ground station's tile cache fills the pack as the craft flies).
//
// RingLayer puts it on a canvas for instruments::draw: the VRX (hud/
// hud_instruments.cpp, the pack in /root/maps) and pcpilot (fpvos_ui.dll, its
// maps folder) show the same map the same way. The tiles are read and decoded
// on a thread of the layer's own, never on the one that draws.
#include "wyvern/instruments/instruments.hpp"
#include "render/canvas.hpp"
#include "wyvern/telemetry/craft_view.h"
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct sqlite3;

// Where the picture lies: its centre in tile units at zoom z, metres a pixel.
struct RingPlace {
    int z = 0;
    double cx = 0, cy = 0, mpp = 1;
    // A point east and north of (lat, lon) on the picture, 0..1.
    void uv(double lat, double lon, float east, float north, float& u, float& v) const;
};

class RingMap {
public:
    static constexpr int kSize = 1024;
    explicit RingMap(std::string pack) : pack_(std::move(pack)) {}
    ~RingMap();
    RingMap(const RingMap&) = delete;
    RingMap& operator=(const RingMap&) = delete;
    // true: the picture changed (pixels() and place() have the new one).
    bool update(double lat, double lon, float metres_wanted);
    // 0xffRRGGBB, kSize x kSize: what Canvas::make_image takes (opaque)
    const std::vector<uint32_t>& pixels() const { return px_; }
    const RingPlace& place() const { return at_; }
    const std::string& error() const { return error_; }

private:
    std::string pack_, error_;
    sqlite3* db_ = nullptr;
    bool tried_ = false, built_ = false;
    int missing_ = 0;                 // tiles the last build did not find
    int64_t retry_at_ = 0;            // ms, steady clock: when to look again
    RingPlace at_;
    std::vector<uint32_t> px_ = std::vector<uint32_t>((size_t)kSize * kSize);
    bool build(double lat, double lon, int z);
};

class RingLayer {
public:
    explicit RingLayer(std::string pack);
    ~RingLayer();
    RingLayer(const RingLayer&) = delete;
    RingLayer& operator=(const RingLayer&) = delete;
    // Before instruments::draw while it is shown, on the thread that draws:
    // the ring's reach into look.ring_m (unless the caller set one) and, once the pack has given a
    // picture of the place, that picture into look.map (this layer's own
    // MapRef). Canvas: the one drawn on.
    void prepare(render::Canvas& canvas, const craft_view& v, int64_t now_us, instruments::Look& look);

private:
    RingMap map_;                     // the worker's
    std::mutex lock_;
    std::condition_variable wake_;
    std::thread worker_;
    bool stop_ = false, asked_ = false, fresh_ = false;
    double lat_ = 0, lon_ = 0;
    float metres_ = 0;
    std::vector<uint32_t> done_;      // the last picture built, and where it lies
    RingPlace done_at_;
    RingPlace shown_at_;              // the drawing thread's: what the image holds
    render::ImageId image_ = 0;
    instruments::MapRef ref_;
    void work();
};
