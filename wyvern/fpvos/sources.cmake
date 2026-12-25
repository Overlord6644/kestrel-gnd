# fpvOS's screens and our flight instruments as one picture (wyvern/fpvos/fpvos_ui.h):
# the one list of its sources, for both programs that show it, so they never
# drift apart:
#   kestrel-gnd on the VRX links them in (wyvern/wyvern.cmake);
#   pcpilot loads them as fpvos_ui.dll (wyvern's pc/fpvos/CMakeLists.txt).
# Paths relative to the kestrel-gnd checkout.
#
# FPVOS_UI_SOURCES: what both build. FPVOS_UI_DLL_SOURCES: what the DLL adds,
# being alone (kestrel-gnd has these in its ui, base and region libraries).

set(FPVOS_UI_SOURCES
    wyvern/fpvos/fpvos_ui.cpp wyvern/fpvos/air_settings.cpp wyvern/fpvos/fpvos_menu.cpp
    wyvern/fpvos/soft_canvas.cpp)
foreach(f font_atlas hud_buffer hud_protocol hud_changes hud_view hud_arena vector_hud hud_renderer
        perspective_text hud_source view view_tricks view_stats idle_scene betaflight)
    list(APPEND FPVOS_UI_SOURCES ui_lvgl/${f}.cpp)
endforeach()

# kestrel-gnd records the HUD into its recordings and plays them back; the DLL
# does neither (wyvern/fpvos/view_no_overlay.cpp stands in for those two files).
set(FPVOS_UI_RECORDING_SOURCES ui_lvgl/view_overlay.cpp ui_lvgl/view_replay_overlay.cpp)

set(FPVOS_UI_DLL_SOURCES
    wyvern/instruments/instruments.cpp wyvern/instruments/ring_map.cpp wyvern/telemetry/craft_view.c wyvern/telemetry/mavlink.c
    base/settings.cpp region/zones.cpp region/zones_data.cpp region/fpv_rules.cpp
    wyvern/fpvos/view_no_overlay.cpp
    motion/tricks.cpp motion/trick_moves.cpp)   # HUD > Trick Score (kestrel-gnd has them in its motion library)
foreach(f model controller hud_data preferences receiver_controls receiver_rows hud_theme
        menu_rows hud_battery keys arena gallery_stats canopy_slots gallery_strip resources)
    list(APPEND FPVOS_UI_DLL_SOURCES ui/${f}.cpp)
endforeach()
