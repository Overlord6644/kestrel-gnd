# The recording's HUD overlay track (ui/overlay_track.hpp) in the VRX Pro's
# build, kept out of CMakeLists.txt but for the line that includes this: the
# model's zlib, the HUD's capture (hud/osd_overlay.cpp), and its test on the
# PC's GPU. The AR9311s' capture is ui_lvgl/view_overlay.cpp.
target_link_libraries(kg_ui PUBLIC ${KESTREL_UI_LIBS})
target_sources(kg_hud PRIVATE hud/osd_overlay.cpp)
target_sources(kg_render PRIVATE render/canvas_readback.cpp)
# The track from the HUD on this machine's GPU (llvmpipe in a container),
# against its screen: not a ctest, as hud_shot is not (see the source).
if(KESTREL_TESTS AND NOT KESTREL_HAL STREQUAL "rockchip")
    add_executable(overlay_vrx_test tools/test/overlay_vrx_test.cpp)
    target_link_libraries(overlay_vrx_test kg_hud kg_radio)
endif()
