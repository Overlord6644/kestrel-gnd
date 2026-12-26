// The camera's settings in the menu's AIR UNIT pages: wyvern-air's MAVLink
// parameters (air/commands/settings.c) as the menu's controls.
#pragma once
#include "ui/backend_state.hpp"
extern "C" {
#include "wyvern/telemetry/mavlink.h"
}
#include <functional>
#include <map>
#include <string>

class AirSettings {
public:
    std::function<void(const uint8_t*, int)> send;   // one frame, to the camera's backend

    void frame(const struct mav_frame& f);                // of the telemetry
    // Asks for what is missing and fills the rows. present: the camera's
    // backend is there.
    void update(kestrel_ui::BackendState& b, bool present, uint64_t now);
    bool knows(const std::string& id) const { return id == "Max Exposure" || id == "Rotate" || id == kAi || id == kChannel; }
    static constexpr const char* kAi = "air_ai";          // the row fpvos_menu adds
    static constexpr const char* kChannel = "link_choice";   // too: only while the ground unit says it can (mabur)
    std::string apply(const std::string& id, int value);

private:
    std::map<std::string, float> have_;
    std::map<std::string, float> ground_;                 // the ground unit's own: LNK_CHAN, LNK_CH1..4
    bool ground_said_ = false;
    uint64_t ground_at_ = 0;
    uint64_t asked_ = 0;
    uint8_t seq_ = 0;
    void set(const char* name, float v, uint8_t to);
    void out(uint32_t id, const mav_pay& p);
};
