#pragma once
// The craft as its telemetry says: MAVLink 2 on a UDP port, beside the video.
// One thread listens; anyone asks for the state as it is now. Nothing heard:
// everything reads as unknown, and nothing of it is drawn.

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

#include "system/flight_telemetry.hpp"
#include "wyvern/telemetry/craft_view.h"

namespace telemetry {

class CraftFeed {
public:
    static CraftFeed& instance();
    ~CraftFeed() { stop(); }

    // Listens on the port (any address: whoever holds a more exact one gets
    // the datagrams instead). heard(): called from its thread after each
    // datagram that changed something.
    bool start(int port, std::function<void()> heard);
    void stop();
    // Every datagram as it came, from its thread (fpvOS takes them so: wyvern/hud/hud_fpvos.cpp).
    void tap(std::function<void(const uint8_t*, int)> t);

    craft_view get() const;
    // A datagram as if it had come in (the tests).
    void feed(const uint8_t* p, int n);

private:
    mutable std::mutex mutex_;
    craft_view view_;
    mav_in in_{};
    bool changed_ = false;
    std::function<void()> heard_;
    std::function<void(const uint8_t*, int)> tap_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    int fd_ = -1;
    CraftFeed() { craft_view_init(&view_); }
    void run();
};

// What the HUD's panels show, taken from the telemetry where it is fresh.
void into_flight(const craft_view& v, uint64_t now_us, BfTelem& t);

}  // namespace telemetry
