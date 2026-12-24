// Host test of wyvern/screencam/screen_cam.hpp: where the webcam's pictures come
// from for the frame the PC chose.
//   g++ -std=c++17 -I. -o screen_cam_test tools/test/screen_cam_test.cpp
#include <cstdio>
#include "wyvern/screencam/screen_cam.hpp"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

using screencam::Source;
using screencam::pick_source;

int main() {
    // No PC: nothing.
    CHECK(pick_source(false, 1920, 1080, false, true, true, 1920, 1080, 0, 0) == Source::None);
    CHECK(pick_source(true, 0, 0, false, true, true, 1920, 1080, 0, 0) == Source::None);
    // 1080p on a 1080p screen, writeback and the VEPU: the display's copy.
    CHECK(pick_source(true, 1920, 1080, false, true, true, 1920, 1080, 0, 0) == Source::Writeback);
    CHECK(pick_source(true, 960, 540, false, true, true, 1920, 1080, 0, 0) == Source::Writeback);
    // 1080p from a 720p screen: the VOP does not scale up - the GPU.
    CHECK(pick_source(true, 1920, 1080, false, true, true, 1280, 720, 0, 0) == Source::Gpu);
    // 720p from 1080p: not a height the VOP writes - the GPU.
    CHECK(pick_source(true, 1280, 720, false, true, true, 1920, 1080, 0, 0) == Source::Gpu);
    // No writeback, no hardware JPEG: the GPU.
    CHECK(pick_source(true, 1920, 1080, false, false, true, 1920, 1080, 0, 0) == Source::Gpu);
    CHECK(pick_source(true, 1920, 1080, false, true, false, 1920, 1080, 0, 0) == Source::Gpu);
    // A refusal lately: the GPU until it is past.
    CHECK(pick_source(true, 1920, 1080, false, true, true, 1920, 1080, 5, 10) == Source::Gpu);
    CHECK(pick_source(true, 1920, 1080, false, true, true, 1920, 1080, 10, 10) == Source::Writeback);
    // Video coming and the composer there: the decoded picture, any size.
    CHECK(pick_source(true, 1280, 720, true, true, true, 1920, 1080, 0, 0) == Source::Decoded);
    CHECK(pick_source(true, 1920, 1080, true, false, true, 1920, 1080, 0, 0) == Source::Decoded);
    CHECK(pick_source(true, 640, 360, true, true, true, 1280, 720, 0, 0) == Source::Decoded);
    // ... not after a writeback refusal either (its own, kept by the caller).
    CHECK(pick_source(true, 1280, 720, true, true, true, 1920, 1080, 5, 10) == Source::Decoded);
    // ... but not without a hardware JPEG, a screen, or an odd size.
    CHECK(pick_source(true, 1280, 720, true, true, false, 1920, 1080, 0, 0) == Source::Gpu);
    CHECK(pick_source(true, 1280, 720, true, false, true, 0, 0, 0, 0) == Source::Gpu);
    CHECK(pick_source(true, 1281, 720, true, false, true, 1920, 1080, 0, 0) == Source::Gpu);
    // No video (decoded false): as before.
    CHECK(pick_source(true, 1920, 1080, false, true, true, 1920, 1080, 0, 0) == Source::Writeback);
    // No PC: nothing, video or not.
    CHECK(pick_source(false, 1280, 720, true, true, true, 1920, 1080, 0, 0) == Source::None);
    // No screen (HDMI out): no writeback.
    CHECK(pick_source(true, 1920, 1080, false, true, true, 0, 0, 0, 0) == Source::Gpu);

    if (fails) { std::printf("%d failed\n", fails); return 1; }
    std::printf("screen_cam_test: all passed\n");
    return 0;
}
