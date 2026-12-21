// Host test of wyvern/uvc/uvc_proto.hpp: the webcam's frames read from a configfs
// tree as uvc_function.sh makes it (a temporary copy here), and the answers
// to the host's PROBE/COMMIT, the pacing and the stalled-reader check.
//   g++ -std=c++17 -I. -o uvc_proto_test tools/test/uvc_proto_test.cpp
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "wyvern/uvc/uvc_proto.hpp"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void put(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) { std::perror(path.c_str()); std::exit(2); }
    std::fputs(text.c_str(), f);
    std::fclose(f);
}

static void frame_dir(const std::string& m, const char* name, int index, int w, int h, const char* intervals,
                      unsigned def) {
    const std::string d = m + "/" + name;
    mkdir(d.c_str(), 0755);
    put(d + "/bFrameIndex", std::to_string(index) + "\n");
    put(d + "/wWidth", std::to_string(w) + "\n");
    put(d + "/wHeight", std::to_string(h) + "\n");
    put(d + "/dwFrameInterval", intervals);
    put(d + "/dwDefaultFrameInterval", std::to_string(def) + "\n");
    put(d + "/dwMaxVideoFrameBufferSize", std::to_string(w * h * 2) + "\n");
}

int main() {
    char tmpl[] = "/tmp/uvc_proto_test.XXXXXX";
    const std::string root = mkdtemp(tmpl);
    const std::string fn = root + "/uvc.0";
    for (const char* p : {"", "/streaming", "/streaming/mjpeg", "/streaming/mjpeg/m"})
        mkdir((fn + p).c_str(), 0755);
    const std::string m = fn + "/streaming/mjpeg/m";
    // listed in an order unlike their indexes: configfs gives no promise
    frame_dir(m, "540p", 2, 960, 540, "83333\n166666\n333333\n", 166666);
    frame_dir(m, "1080p", 1, 1920, 1080, "333333\n83333\n166666\n", 83333);

    const auto frames = uvc::read_frames(fn);
    CHECK(frames.size() == 2);
    CHECK(frames[0].index == 1 && frames[0].w == 1920 && frames[0].h == 1080);
    CHECK(frames[1].index == 2 && frames[1].w == 960 && frames[1].h == 540);
    CHECK(frames[0].intervals.size() == 3 && frames[0].intervals[0] == 83333 && frames[0].intervals[2] == 333333);
    CHECK(frames[0].def_interval == 83333 && frames[0].max_buffer == 1920u * 1080 * 2);
    CHECK(uvc::interval_hz(83333) == 120 && uvc::interval_hz(166666) == 60 && uvc::interval_hz(333333) == 30);
    CHECK(uvc::read_frames(root + "/none").empty());

    // The defaults: the first frame at its own rate.
    uvc::Control d = uvc::answer(frames, nullptr, uvc::kBulkPayload);
    CHECK(d.bFormatIndex == 1 && d.bFrameIndex == 1 && d.dwFrameInterval == 83333);
    CHECK(d.dwMaxPayloadTransferSize == 153600 && d.dwMaxVideoFrameSize == 1920u * 1080 * 2);
    CHECK(d.bmFramingInfo == 3 && d.bPreferedVersion == 1 && d.bmHint == 1);

    // The host asks for the small frame at 50 fps: 60, the nearest offered.
    uvc::Control a{};
    a.bFormatIndex = 1;
    a.bFrameIndex = 2;
    a.dwFrameInterval = 200000;
    uvc::Control r = uvc::answer(frames, &a, 1024);
    CHECK(r.bFrameIndex == 2 && r.dwFrameInterval == 166666 && r.dwMaxVideoFrameSize == 960u * 540 * 2);
    CHECK(r.dwMaxPayloadTransferSize == 1024);
    // An interval of 0 (any): the frame's default.
    a.dwFrameInterval = 0;
    CHECK(uvc::answer(frames, &a, 1024).dwFrameInterval == 166666);
    // A frame that is not there: the first.
    a.bFrameIndex = 7;
    a.dwFrameInterval = 333333;
    r = uvc::answer(frames, &a, 1024);
    CHECK(r.bFrameIndex == 1 && r.dwFrameInterval == 333333);
    // Bounds.
    CHECK(uvc::bound(frames, false, 1024).bFrameIndex == 1 && uvc::bound(frames, false, 1024).dwFrameInterval == 83333);
    CHECK(uvc::bound(frames, true, 1024).bFrameIndex == 2 && uvc::bound(frames, true, 1024).dwFrameInterval == 333333);
    // No frames at all: an answer still, frame 0.
    CHECK(uvc::answer({}, nullptr, 512).bFrameIndex == 0);

    // Pacing at 120 fps: on the grid, a late picture does not shift it, a
    // long pause restarts it.
    uvc::Pacer p;
    p.set_interval(83333);
    CHECK(p.period_us == 8333);
    CHECK(p.due(1000000));
    CHECK(!p.due(1005000));
    CHECK(p.due(1008400));                      // due at 1008333
    CHECK(p.next_us == 1016666);
    CHECK(p.due(1017000));                      // late by 0.3 ms: the grid holds
    CHECK(p.next_us == 1024999);
    CHECK(p.due(2000000));                      // a pause: from now
    CHECK(p.next_us == 2008333);
    int n = 0;
    for (uint64_t t = 3000000; t < 4000000; t += 1000) n += p.due(t);
    CHECK(n >= 119 && n <= 121);

    // The reader: bulk never says it stopped; pictures queued and none back
    // for 1.5 s mean the PC has closed the camera.
    uvc::Reader rd;
    CHECK(rd.reading(0));
    rd.sent(1000000);
    CHECK(rd.reading(2000000));
    rd.back(2000000, true);
    rd.sent(2100000);
    CHECK(rd.reading(3400000));
    CHECK(!rd.reading(3600000));
    rd.back(3700000, false);                    // taken again: reading
    CHECK(rd.reading(9000000));

    std::system(("rm -rf " + root).c_str());
    if (fails) { std::printf("%d failed\n", fails); return 1; }
    std::printf("uvc_proto_test: all passed\n");
    return 0;
}
