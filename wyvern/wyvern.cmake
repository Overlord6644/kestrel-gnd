# Wyvern's parts of kestrel-gnd (wyvern/README.md), included by CMakeLists.txt
# once, before the msp part. Each is a part of its own (kestrel_module), and
# what they add to gehee's parts goes through these lists, the only names
# CMakeLists.txt knows of ours:
#   WYVERN_MSP_DEPS     the msp part reads the craft's MAVLink too
#   WYVERN_HUD_FOLDERS  folders of ours built into the hud part
#   WYVERN_HUD_DEPS     the parts those need
#   WYVERN_HUD_SOURCES  their sources
#   WYVERN_HUD_LIBS     their libraries
#   WYVERN_APP_DEPS     what main.cpp starts of ours
set(_w "${CMAKE_CURRENT_SOURCE_DIR}")

# The craft's MAVLink telemetry, beside the video (telemetry/craft_feed.hpp).
kestrel_module(telemetry FOLDERS wyvern/telemetry DEPS system
    SOURCES wyvern/telemetry/craft_feed.cpp wyvern/telemetry/craft_view.c wyvern/telemetry/mavlink.c)

# fpvOS's screens as a picture (fpvos/fpvos_ui.h, hud/hud_fpvos.cpp): the LVGL
# frontend drawn in software over the video, with KESTREL_FPVOS set; the same
# sources as pcpilot's fpvos_ui.dll (fpvos/sources.cmake).
set(KESTREL_LVGL_SOURCE_DIR "" CACHE PATH "LVGL 9.2 sources (pcpilot's pc/lvgl), else fetched")
set(LV_CONF_PATH "${_w}/ui_lvgl/lv_conf.h" CACHE STRING "" FORCE)
foreach(o EXAMPLES DEMOS THORVG_INTERNAL)
    set(LV_CONF_BUILD_DISABLE_${o} ON CACHE BOOL "" FORCE)
endforeach()
if(KESTREL_LVGL_SOURCE_DIR)
    add_subdirectory("${KESTREL_LVGL_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/lvgl" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(lvgl GIT_REPOSITORY https://github.com/lvgl/lvgl.git
        GIT_TAG 7f07a129e8d77f4984fff8e623fd5be18ff42e74)
    FetchContent_MakeAvailable(lvgl)
endif()
target_sources(lvgl PRIVATE "${_w}/ui_lvgl/argb_blend.c")
# ui_lvgl's files include each other by name: for lvgl's own (lv_conf.h) and for its users
target_include_directories(lvgl PUBLIC "${_w}/ui_lvgl")
include(wyvern/fpvos/sources.cmake)
# The ring map reads MBTiles packs.
pkg_check_modules(SQLITE REQUIRED sqlite3)

# The screen as a USB webcam (uvc/): the gadget's UVC function fed JPEGs, from
# the display's writeback through the hardware encoder (screencam/), or of
# what the GPU draws for it (hud/hud_webcam.cpp), compressed by libjpeg-turbo.
# Without libjpeg-turbo (a PC build) only the encoder's are sent.
find_library(TURBOJPEG_LIB NAMES turbojpeg)
if(TURBOJPEG_LIB)
    kestrel_module(uvc FOLDERS wyvern/uvc DEPS base SOURCES wyvern/uvc/uvc_out.cpp LIBS ${TURBOJPEG_LIB})
    target_compile_definitions(kg_uvc PRIVATE KESTREL_TURBOJPEG=1)
else()
    kestrel_module(uvc FOLDERS wyvern/uvc DEPS base SOURCES wyvern/uvc/uvc_out.cpp)
endif()
kestrel_module(screencam FOLDERS wyvern/screencam DEPS uvc display hal latency
    SOURCES wyvern/screencam/screen_cam.cpp)

set(WYVERN_MSP_DEPS telemetry)
set(WYVERN_HUD_FOLDERS wyvern/hud wyvern/instruments wyvern/fpvos)
set(WYVERN_HUD_DEPS ui_lvgl telemetry uvc latency)
set(WYVERN_HUD_SOURCES
    wyvern/instruments/instruments.cpp wyvern/instruments/ring_map.cpp
    wyvern/hud/hud_instruments.cpp wyvern/hud/hud_fpvos.cpp wyvern/hud/hud_webcam.cpp
    ${FPVOS_UI_SOURCES} ${FPVOS_UI_RECORDING_SOURCES})
set(WYVERN_HUD_LIBS ${SQLITE_LIBRARIES} lvgl)
set(WYVERN_APP_DEPS uvc screencam)
