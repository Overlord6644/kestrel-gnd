# What Wyvern changes in gehee's files

Everything else of ours is in files of our own (README.md). A rebase on
gehee's `next` can only conflict here.

## General: not about Wyvern, kept as commits of their own

| File | Change | Why |
|---|---|---|
| `base/settings.cpp`, `region/zones.cpp`, `ui/resources.cpp`, `ui_lvgl/hud_buffer.cpp`, `ui_lvgl/hud_protocol.cpp`, `ui_lvgl/hud_source.cpp` | `_WIN32` branches | the LVGL screens build on Windows (pcpilot's DLL) |
| `CMakeLists.txt` (AR8030) | `radio/bb_none.cpp` as a library of its own | a build without `libar8030_client.so` |
| `hal/rockchip/mpp_encoder.*`, `hal/rockchip/rga_compositor.*` | input buffers 16 rows aligned | the encoder reads whole 16-row blocks: past the buffer at 1080 |
| `display/display.hpp`, `display/drm.*`, `display/kms/drm.*`, `CMakeLists.txt` (display) | `Display::writeback()`, a commit hook in `modeset_output` | the screen copied back by the VOP, armed per picture |
| `platform/platform.hpp`, `platform/pc.cpp`, `platform/vrx_pro.cpp`, `CMakeLists.txt` (hal) | `make_jpeg_encoder()` | JPEG on the VEPU |
| `render/canvas.hpp`, `render/canvas_gles.*` | `Canvas::read_pixels()` | a layer read back (the webcam's GPU picture) |

## The Sphere Link, as a board

| File | Change |
|---|---|
| `cmake/features.cmake`, `kestrel_gnd_features.h.in` | `KESTREL_BOARD=spherelink`; its panel `platform/sphere_link_panel.cpp` (the GPIO buttons) |
| `bsp/board.cpp`, `bsp/bsp.hpp` | its `Board` |
| `CMakeLists.txt` (radio) | `radio/rtp_link.cpp`, `radio/rtp_depay.cpp`; their test |
| `app/wiring.cpp` | its radio: RTP from the system's (APFPV or WFB-ng), the telemetry started |
| `app/main.cpp` | no baseband watchdog on it |
| `display/settings.hpp` | more commit margin on its 6.1 kernel |
| `display/drm.cpp` | `KESTREL_HEADLESS=1`: with no screen, a virtual one (the HDMI connector forced on, a standard timing) instead of waiting for a screen - the webcam's pictures on a box with no screen |

## Wyvern's parts

| File | Change | Part |
|---|---|---|
| `CMakeLists.txt` | `include(wyvern/wyvern.cmake)`, `${WYVERN_*}` in msp, hud and app, `include(wyvern/tests.cmake)` | all |
| `cmake/ascent.cmake` | the telemetry's sources in `kg_msp` | telemetry |
| `msp/msp_osd.cpp` | the craft's MAVLink into the flight facts | telemetry |
| `hud/hud_strip.cpp`, `ui/backend_state.hpp`, `ui/controller.hpp` | the link warning as the telemetry judges it | telemetry |
| `ui/menu_caps.hpp`, `ui/menu_rows.cpp`, `ui/model.*`, `ui/preferences.cpp`, `ui/settings.hpp`, `hud/osd_menu_rows.cpp` | HUD > Instruments | instruments |
| `hud/osd.hpp`, `hud/osd_frame.cpp` | `draw_instruments()` in the frame | instruments |
| `tools/test/hud_shot.cpp` | `HUD_SHOT_FLIGHT`: the instruments from telemetry | instruments |
| `ui/model.hpp`, `ui/hud_data.cpp` | `Model::panel_rows`: the canopy's spots filled after the layout | fpvOS library |
| `hud/osd.hpp`, `hud/osd.cpp`, `hud/osd_frame.cpp`, `hud/osd_keys.cpp`, `hud/osd_video.cpp` | fpvOS's picture in place of this HUD, its keys, its video clock | fpvOS library |
| `hud/osd.hpp`, `hud/osd_frame.cpp`, `app/main.cpp` | the webcam's picture taken, the webcam started (before the display: a headless box waits there for a screen, and the USB gadget stays off until the webcam's node is open) and stopped | webcam |
| `hud/osd_frame.cpp` | Record on Arm stands aside while pcpilot records | pcpilot |
| `CMakeLists.txt` | `include(wyvern/latency/latency.cmake)` before the radio part, `latency` in its DEPS | latency |
| `radio/rtp_link.*` | the camera's capture times from wyvern-gnd's relay (`wyvern/latency/air_times.hpp`): `picture_start` fills the timing, each slice gets the encoder's time, the relay's socket polled beside the video | latency |
| `radio/video_out.*` | the SPS's luma height kept, given to a picture whose radio times the capture but not the rows | latency |
