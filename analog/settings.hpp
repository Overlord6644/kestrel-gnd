#pragma once
// The analog receiver's settings (see Setting, base/settings.hpp): RADIO's
// rows while the receiver is ANALOG, and RADIO > Receiver itself, which the
// box starts in.
#include <string>

#include "base/settings.hpp"

namespace analog::setting {

inline constexpr Setting<bool> analog_receiver{"analog_receiver", false}; // RADIO > Receiver: false HD, true ANALOG
inline constexpr Setting<int> analog_freq_mhz{"analog_freq_mhz", 5740};    // the channel, MHz (F1)
inline constexpr Setting<int> analog_antenna{"analog_antenna", 0};         // 0 auto, 1 A, 2 B
inline constexpr Setting<int> analog_standard{"analog_standard", 0};       // 0 auto, 1 NTSC, 2 PAL
inline constexpr Setting<int> analog_sharpness{"analog_sharpness", 2};     // 0 soft .. 3 crisp
inline constexpr Setting<int> analog_noise_reduction{"analog_noise_reduction", 1};
inline constexpr Setting<int> analog_colour{"analog_colour", 1};

// VIDEO > Save Preset: preset n's (1 .. 3) copy of the setting `key` (an
// option's key, or analog_sharpness / analog_noise_reduction /
// analog_colour), "analog_preset<n>_<key without analog_>"; and whether it
// holds one.
inline MadeSetting<int> analog_preset(int n, const char* key, int def) {
    const std::string k = key;
    return {"analog_preset" + std::to_string(n) + "_" + (k.compare(0, 7, "analog_") == 0 ? k.substr(7) : k), def};
}
inline MadeSetting<bool> analog_preset_saved(int n) {
    return {"analog_preset" + std::to_string(n) + "_saved", false};
}

}  // namespace analog::setting
