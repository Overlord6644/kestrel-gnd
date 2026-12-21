// HUD > Instruments: the flight instruments (wyvern/instruments/instruments.hpp) while an
// aircraft's telemetry is heard, out of the way of the menu.
#include "base/time_util.h"
#include "wyvern/instruments/instruments.hpp"
#include "hud/osd_detail.hpp"
#include "wyvern/telemetry/craft_feed.hpp"
#include "wyvern/instruments/ring_map.hpp"
#include <cstdlib>

namespace {
// The ring map's pack: the one map_sync.sh copies from pcpilot, or
// KESTREL_MAP_PACK. One canvas, one layer, for the program's life.
RingLayer& ring_layer() {
    const char* pack = std::getenv("KESTREL_MAP_PACK");
    static RingLayer layer(pack && *pack ? pack : "/root/maps/swisstopo.mbtiles");
    return layer;
}
}  // namespace

void OSD::draw_instruments(Frame& f) {
    if (!prefs_.instruments || !f.hud_panels) return;
    const craft_view v = telemetry::CraftFeed::instance().get();
    const HudTheme& t = hud_theme_current();
    instruments::Look l{};
    l.mvp = f.mvp_c;
    l.frustum_w = f.frustum_w;
    l.frustum_h = f.frustum_h;
    std::copy(t.text, t.text + 3, l.text);
    std::copy(t.accent, t.accent + 3, l.accent);
    std::copy(t.warn, t.warn + 3, l.warn);
    std::copy(t.crit, t.crit + 3, l.crit);
    l.fade = 1.0f - ui_wake_;
    const int64_t now = (int64_t)get_time_us();
    ring_layer().prepare(*canvas_, v, now, l);
    instruments::draw(*canvas_, v, now, l);
}
