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
    bool knows(const std::string& id) const { return id == "Max Exposure" || id == "Rotate" || id == kAi; }
    static constexpr const char* kAi = "air_ai";          // the row fpvos_menu adds
    std::string apply(const std::string& id, int value);

private:
    std::map<std::string, float> have_;
    uint64_t asked_ = 0;
    uint8_t seq_ = 0;
    void set(const char* name, float v);
    void out(uint32_t id, const mav_pay& p);
};
