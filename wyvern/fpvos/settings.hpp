#pragma once
// fpvOS's own choices in its settings file (KESTREL_FPVOS_CONF on the VRX,
// pcpilot's fpvos.conf): the HUD rows only fpvOS's screens have
// (wyvern/fpvos/fpvos_menu.hpp). The rest of that file is the UI's
// (ui/settings.hpp).

#include "base/settings.hpp"

namespace fpvos::setting {

// HUD > Map: the ring's map under the compass, on or off.
inline constexpr Setting<bool> map{"fpvos_map", true};
// HUD > Map Range: how far the ring reaches, 0 CLOSE (half), 1 AUTO, 2 WIDE (twice).
inline constexpr Setting<int> map_range{"fpvos_map_range", 1};
// HUD > Latency: the goggles row's latency figure, on or off.
inline constexpr Setting<bool> latency{"fpvos_latency", true};

}  // namespace fpvos::setting
