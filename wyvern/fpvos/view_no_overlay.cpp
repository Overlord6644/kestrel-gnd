// The LVGL view's recording parts (ui_lvgl/view_overlay.cpp: the HUD track
// written into a recording; view_replay_overlay.cpp: a recording's HUD played
// back), for fpvos_ui.dll: pcpilot records and plays its own way, and the
// track's encoder needs zlib and POSIX. Nothing captured, nothing replayed.
#include "ui_lvgl/view.hpp"

namespace kestrel_ui {
void View::set_overlay(overlay::Encoder*) {}
bool View::overlay_snapshot(int, int, int, int, int, std::vector<uint32_t>&) { return false; }
void View::capture_overlay() {}
void View::update_replay_overlay() {}
void View::draw_replay_overlay(lv_layer_t*) {}
}  // namespace kestrel_ui
