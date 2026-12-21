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

# The ring map reads MBTiles packs.
pkg_check_modules(SQLITE REQUIRED sqlite3)

set(WYVERN_MSP_DEPS telemetry)
set(WYVERN_HUD_FOLDERS wyvern/hud wyvern/instruments)
set(WYVERN_HUD_DEPS telemetry)
set(WYVERN_HUD_SOURCES
    wyvern/instruments/instruments.cpp wyvern/instruments/ring_map.cpp
    wyvern/hud/hud_instruments.cpp)
set(WYVERN_HUD_LIBS ${SQLITE_LIBRARIES})
