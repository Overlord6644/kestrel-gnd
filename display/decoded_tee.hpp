#pragma once
// The USB webcam's copy of each decoded picture (wyvern/screencam/screen_cam.cpp),
// taken as the renderer gets it - not from the screen: the webcam then follows
// the camera's own rate (up to its 90 or 120 fps, where a 60 Hz screen shows
// 60), and nothing the screen does for its own latency (early pictures,
// halves) is turned off for it, as recording the screen does (screen_tap.hpp).
//
// Only while the webcam wants pictures; then the newest one is held (its
// decoder buffer kept from being decoded into again, DecodedUnit::hold), one
// at a time, and let go when a newer one comes. Header only: the renderer
// (display/) and the webcam (wyvern/screencam/) both use it.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

#include "base/time_util.h"
#include "hal/picture.hpp"

class DecodedTee {
public:
    static DecodedTee& instance() {
        static DecodedTee t;
        return t;
    }

    void set_wanted(bool on) {
        if (wanted_.exchange(on) && !on) drop();
    }
    bool wanted() const { return wanted_.load(std::memory_order_relaxed); }

    // The renderer, each picture as it comes: a whole one (not an early one,
    // whose rest is still being decoded), from the hardware decoder.
    void offer(const std::shared_ptr<DecodedUnit>& du) {
        if (!wanted() || !du || du->early || !du->has_prime_fd || du->prime_fd < 0) return;
        auto held = std::make_shared<DecodedUnit>(*du);
        if (!held->frame_ref && held->hold && held->buf) held->frame_ref = held->hold(held->buf);
        std::shared_ptr<DecodedUnit> old;
        {
            std::lock_guard<std::mutex> lk(m_);
            old.swap(latest_);
            latest_ = std::move(held);
            seq_++;
        }
        last_us_.store(get_time_us(), std::memory_order_relaxed);
        cv_.notify_all();
        // old goes here, outside the lock: its buffer back to the decoder.
    }

    // When the last picture came (0: none yet).
    uint64_t last_us() const { return last_us_.load(std::memory_order_relaxed); }

    // The newest picture after seq (seq then names it), waiting up to ms;
    // null if none came. Held by the caller until done().
    std::shared_ptr<DecodedUnit> take(uint64_t& seq, int ms) {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return latest_ && seq_ != seq; });
        if (!latest_ || seq_ == seq) return nullptr;
        seq = seq_;
        busy_ = true;
        return latest_;
    }
    // The caller let go of what take() gave it.
    void done() {
        {
            std::lock_guard<std::mutex> lk(m_);
            busy_ = false;
        }
        cv_.notify_all();
    }

    // Let go of the picture held, now - after a composite in progress (a few
    // ms). The decoder, before it puts its buffers back on a resolution change
    // (DrmDevice::drop_screen_pictures, as for ScreenTap::drop_pictures).
    void drop() {
        std::shared_ptr<DecodedUnit> old;
        {
            std::unique_lock<std::mutex> lk(m_);
            cv_.wait_for(lk, std::chrono::milliseconds(200), [this] { return !busy_; });
            old.swap(latest_);
        }
    }

private:
    DecodedTee() = default;
    std::atomic<bool> wanted_{false};
    std::atomic<uint64_t> last_us_{0};
    std::mutex m_;
    std::condition_variable cv_;
    std::shared_ptr<DecodedUnit> latest_;
    uint64_t seq_ = 0;
    bool busy_ = false;
};
