#include "ui/receiver_rows.hpp"
#include "base/no_signal.hpp"

#include <cstdio>

namespace kestrel_ui {
namespace {
ReceiverControl& fresh(BackendState& b, const char* id) {
    ReceiverControl& c = b.controls[id];
    c = {};
    c.known = c.enabled = true;
    return c;
}
}  // namespace

void trick_controls(BackendState& b, int mode, int best) {
    ReceiverControl& c = fresh(b, "trick_mode");
    c.value = mode;
    c.live = true;
    c.choices = {{1, "AUTO"}, {2, "ON"}, {0, "OFF"}};
    for (const auto& x : c.choices) if (x.value == mode) c.text = x.label;
    c.help = "Flips, rolls, spins and loops, read from the camera's IMU, scored over the picture: tricks "
             "within 2.5 s of each other make a combo. Disarming shows the flight's score. AUTO scores only "
             "while armed; ON scores disarmed too, for trying it on the bench (put it down for 5 s to end the "
             "flight).";
    if (best > 0) c.help += " Best flight: " + std::to_string(best) + ".";
    ReceiverControl& lib = fresh(b, "trick_library");
    lib.action = true;
    lib.hint = lib.text = "ENTER: OPEN";
}

void no_signal_control(BackendState& b, int value, bool snow) {
    auto& c = b.controls["no_signal"];
    c = {};
    c.known = c.enabled = c.live = true;
    c.value = value;
    c.choices = {{base::kNoSignalIdle, "IDLE SCREEN"}, {base::kNoSignalLast, "LAST PICTURE"}};
    c.choice_help = {"While no picture comes: back to the idle screen after 1.5 s, and into the picture again "
                     "with the first one.",
                     "While no picture comes: the last picture stays on the screen."};
    if (snow) {
        c.choices.insert(c.choices.begin(), {base::kNoSignalSnow, "SNOW"});
        c.choice_help.insert(c.choice_help.begin(), "While no picture comes: the analog receiver's snow, as received. "
                                                    "HD has none to show: the last picture stays.");
    }
    for (const auto& x : c.choices) if (x.value == value) c.text = x.label;
}

void dvr_source_control(BackendState& b, bool screen_source, bool screen) {
    static const char* const kFpv = "Records the FPV stream as the air unit sends it: full quality, no HUD.\n"
                                    "No impact on the FPV feed's latency.";
    ReceiverControl& c = fresh(b, "dvr_source");
    if (!screen_source) {   // a reading, not a choice: no help
        c.text = "FPV";
        c.help.clear();
        return;
    }
    c.value = screen ? 1 : 0;
    c.choices = {{0, "FPV"}, {1, "SCREEN"}};
    c.text = c.choices[size_t(c.value)].label;
    c.choice_help = {kFpv, "Records the screen - video and HUD, as you see them - 60 times a second.\n"
                           "Adds about 1 ms to the FPV feed's latency while recording."};
}

std::string storage_text(int64_t bytes) {
    if (bytes < 0) return "--";
    char t[32];
    const double gb = double(bytes) / 1073741824.0;
    if (gb >= 10.0) std::snprintf(t, sizeof(t), "%.0f GB", gb);
    else if (gb >= 1.0) std::snprintf(t, sizeof(t), "%.1f GB", gb);
    else std::snprintf(t, sizeof(t), "%.0f MB", gb * 1024.0);
    return t;
}

void dvr_storage_controls(BackendState& b, const std::string& folder, int64_t free_bytes, const std::string& why_not) {
    fresh(b, "folder").text = folder;
    ReceiverControl& space = fresh(b, "space");
    space.text = storage_text(free_bytes);
    space.reason = why_not;
}
}  // namespace kestrel_ui
