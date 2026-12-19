#pragma once
// What this receiver's video hardware has done since it started, counted for
// SYSTEM > Debug's figures (ui/resources.hpp), which reads them once a second: the
// decoder's pictures out and pictures dropped (hal/v4l2/vdec_v4l2, and the
// strips' decoders, hal/artosyn/wave5_strips: a picture of strips is one),
// and the recording encoder's pictures (hal/artosyn/wave5_rec_encoder).
// Across decoders made and gone, so a second's count is the difference.
// Relaxed atomics: one add a picture.
#include <atomic>
#include <cstdint>

namespace hal::video_counts {

inline std::atomic<uint64_t> decoded{0}, dropped{0}, encoded{0};

inline void add(std::atomic<uint64_t>& count, uint64_t n = 1) { count.fetch_add(n, std::memory_order_relaxed); }

// A decoder's own count that also adds to one of the totals above: its
// ++, += and load() as the std::atomic it stands in for.
class Tally {
public:
    explicit Tally(std::atomic<uint64_t>& total) : total_(total) {}
    Tally& operator++() { return *this += 1; }
    Tally& operator+=(uint64_t n) {
        own_.fetch_add(n, std::memory_order_relaxed);
        add(total_, n);
        return *this;
    }
    uint64_t load() const { return own_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> own_{0};
    std::atomic<uint64_t>& total_;
};

}  // namespace hal::video_counts
