#pragma once
// The flight instruments over the picture: horizon and pitch ladder, speed
// and height tapes, compass, the way home, climb and load, warnings, and the
// boxes of the camera's detector. Everything comes from craft_view; what has
// not been heard for two seconds is not drawn.
//
// Drawn through render::Canvas only, so any screen with a canvas can use it.

#include <cstdint>

#include "render/canvas.hpp"
#include "wyvern/telemetry/craft_view.h"

namespace instruments {

// The ring map's picture, made by whoever has the tiles: where the craft is on
// it (u, v from 0 to 1) and how far one metre east and north moves on it.
struct MapRef {
    render::ImageId image = 0;     // 0: no picture, the ring alone
    float u = 0.5f, v = 0.5f, du_east = 0, dv_north = 0;
};

struct Look {
    const float* mvp;             // the steady screen: frustum units, centre 0,0
    float frustum_w, frustum_h;   // half the screen
    float text[3], accent[3], warn[3], crit[3];   // the theme's
    float fade = 1.0f;            // 0: not there
    const MapRef* map = nullptr;
    float ring_m = 0;             // the ring's reach; 0: ring_metres()
};

// Metres from the craft to the ring's rim: wider the faster it goes.
float ring_metres(const craft_view& v, int64_t now_us);

void draw(render::Canvas& canvas, const craft_view& v, int64_t now_us, const Look& look);

}  // namespace instruments
