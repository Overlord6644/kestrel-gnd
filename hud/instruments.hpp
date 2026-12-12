#pragma once
// The flight instruments over the picture: horizon and pitch ladder, speed
// and height tapes, compass, the way home, climb and load, warnings, and the
// boxes of the camera's detector. Everything comes from craft_view; what has
// not been heard for two seconds is not drawn.
//
// Drawn through render::Canvas only, so any screen with a canvas can use it.

#include <cstdint>

#include "render/canvas.hpp"
#include "telemetry/craft_view.h"

namespace instruments {

struct Look {
    const float* mvp;             // the steady screen: frustum units, centre 0,0
    float frustum_w, frustum_h;   // half the screen
    float text[3], accent[3], warn[3], crit[3];   // the theme's
    float fade = 1.0f;            // 0: not there
};

void draw(render::Canvas& canvas, const craft_view& v, int64_t now_us, const Look& look);

}  // namespace instruments
