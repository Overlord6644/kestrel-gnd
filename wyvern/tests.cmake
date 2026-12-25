# Wyvern's tests (wyvern/tests/), run by ctest with gehee's: included from
# CMakeLists.txt's KESTREL_TESTS block.
function(wyvern_test name)
    add_executable(${name} wyvern/tests/${name}.cpp)
    foreach(_part IN LISTS ARGN)
        target_link_libraries(${name} kg_${_part})
    endforeach()
    target_link_libraries(${name} pthread)
    add_test(NAME ${name} COMMAND ${name})
endfunction()
wyvern_test(craft_feed_test telemetry)   # the craft's MAVLink, read as it comes
wyvern_test(uvc_proto_test)              # uvc/uvc_proto.hpp: the webcam's controls, header only
wyvern_test(screen_cam_test)             # screencam/screen_cam.hpp: the source picked, header only
wyvern_test(air_times_test latency)       # latency/air_times: the relay's capture times, matched
wyvern_test(fpvos_menu_test hud)        # fpvos/fpvos_menu: the menu fitted to an OpenIPC camera
