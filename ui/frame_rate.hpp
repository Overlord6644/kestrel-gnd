#pragma once
// The FPS counter (the first line of SYSTEM > Debug's figures), as every receiver shows it: frames a
// second over the last second, and the slowest one's work, its wait left out
// ("60 FPS  MAX 4.2 MS"). The AR9311s count their UI loop, one a refresh
// while it keeps up (app/ascent_main.cpp); the VRX Pro its HUD frames, which
// it draws when something changes and otherwise on a steady heartbeat
// (hud/osd.cpp). Both draw it as ui/resources.hpp says.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace kestrel_ui {
class FrameRate {
public:
    // A frame done at ended_us, its work work_us. True when a new reading is
    // out, once a second; the first frame only starts the count.
    bool frame(uint64_t ended_us, uint64_t work_us) {
        if (start_ == 0) { start_ = ended_us; return false; }
        ++frames_;
        slowest_us_ = std::max(slowest_us_, work_us);
        if (ended_us - start_ < 1000000) return false;
        char out[48];
        std::snprintf(out, sizeof(out), "%.0f FPS  MAX %.1f MS", frames_ * 1e6 / double(ended_us - start_),
                      slowest_us_ / 1000.0);
        text_ = out;
        start_ = ended_us; frames_ = slowest_us_ = 0;
        return true;
    }
    // The last reading ("" before the first).
    const std::string& text() const { return text_; }
    // Switched off: count afresh, from nothing, when it is next on.
    void reset() { *this = FrameRate(); }

private:
    uint64_t start_ = 0, frames_ = 0, slowest_us_ = 0;
    std::string text_;
};
}  // namespace kestrel_ui
