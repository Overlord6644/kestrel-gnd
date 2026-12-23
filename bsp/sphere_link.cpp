// Eachine Sphere Link (RK3566, Radxa Zero 3). Its buttons are plain GPIO lines
// (read by platform/sphere_link_panel.cpp), not a resistor ladder; no supply
// reading, no AR8030 image.
#include "bsp/bsp.hpp"

namespace bsp {

static const Board kSphereLink = {
    "sphere_link",
    { { "", 0, 1 }, 0, 0, nullptr, 0 },
    { { "", 0, 1 }, 0 },
    { { "", 0, 1 }, 1, 0, 1 },
    { "/sys/class/thermal/thermal_zone0/temp", "", "" },
    { "" },
    { { "", "", 0 }, { "", "", 0 } },
    { { "", 0, 0, 0, 0 }, { "", 0, 1 }, 0, 0, { "", 0, 0, 0, 0 } },
};

const Board &sphere_link() { return kSphereLink; }

}  // namespace bsp
