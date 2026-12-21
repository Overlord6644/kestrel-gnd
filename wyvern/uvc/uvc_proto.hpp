#pragma once
// The webcam's side of UVC (uvc_out.cpp), kept apart from the device so a
// host test checks it (tools/test/uvc_proto_test.cpp): the frames the gadget
// offers, as uvc_function.sh made them in configfs, and the answer to the
// host's PROBE and COMMIT - which frame, at which rate, in which payloads.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <vector>

namespace uvc {

// The streaming control (UVC 1.1, 34 bytes), as the host and the kernel's
// struct uvc_streaming_control lay it out.
struct __attribute__((packed)) Control {
    uint16_t bmHint;
    uint8_t  bFormatIndex;
    uint8_t  bFrameIndex;
    uint32_t dwFrameInterval;                   // 100 ns units
    uint16_t wKeyFrameRate, wPFrameRate, wCompQuality, wCompWindowSize, wDelay;
    uint32_t dwMaxVideoFrameSize;
    uint32_t dwMaxPayloadTransferSize;
    uint32_t dwClockFrequency;
    uint8_t  bmFramingInfo, bPreferedVersion, bMinVersion, bMaxVersion;
};
static_assert(sizeof(Control) == 34, "UVC 1.1 streaming control");

// One frame of the MJPEG format: its size and the rates it is offered at.
struct Frame {
    int index = 0;                              // bFrameIndex, from 1
    int w = 0, h = 0;
    uint32_t def_interval = 0;                  // 100 ns units
    std::vector<uint32_t> intervals;            // as listed, fastest first after sort
    uint32_t max_buffer = 0;                    // dwMaxVideoFrameBufferSize
};

// A bulk payload's size: the kernel's (f_uvc.c sets max_payload_size from the
// video's imagesize when the function binds - its 320x240 YUYV default -
// before anyone sets a format). The host must be told the same.
constexpr uint32_t kBulkPayload = 320 * 240 * 2;

inline uint32_t interval_hz(uint32_t interval) { return interval ? (10000000u + interval / 2) / interval : 0; }

namespace detail {
inline bool read_file(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    char buf[512];
    out.clear();
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}
inline std::vector<uint32_t> numbers(const std::string& s) {
    std::vector<uint32_t> v;
    const char* p = s.c_str();
    while (*p) {
        char* end;
        const unsigned long x = std::strtoul(p, &end, 0);
        if (end == p) { p++; continue; }
        v.push_back((uint32_t)x);
        p = end;
    }
    return v;
}
inline uint32_t number(const std::string& path, uint32_t def) {
    std::string s;
    if (!read_file(path, s)) return def;
    const auto v = numbers(s);
    return v.empty() ? def : v[0];
}
}  // namespace detail

// The MJPEG format's frames in a function's configfs (fn: .../functions/uvc.0),
// by bFrameIndex. Empty if there are none.
inline std::vector<Frame> read_frames(const std::string& fn) {
    std::vector<Frame> out;
    const std::string dir = fn + "/streaming/mjpeg/m";
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string p = dir + "/" + e->d_name;
        Frame f;
        f.w = (int)detail::number(p + "/wWidth", 0);
        f.h = (int)detail::number(p + "/wHeight", 0);
        if (f.w <= 0 || f.h <= 0) continue;
        f.index = (int)detail::number(p + "/bFrameIndex", 0);
        f.def_interval = detail::number(p + "/dwDefaultFrameInterval", 333333);
        f.max_buffer = detail::number(p + "/dwMaxVideoFrameBufferSize", (uint32_t)(f.w * f.h * 2));
        std::string s;
        if (detail::read_file(p + "/dwFrameInterval", s)) f.intervals = detail::numbers(s);
        if (f.intervals.empty()) f.intervals.push_back(f.def_interval);
        std::sort(f.intervals.begin(), f.intervals.end());
        out.push_back(f);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const Frame& a, const Frame& b) { return a.index < b.index; });
    // no bFrameIndex (an older kernel): as listed
    for (size_t i = 0; i < out.size(); i++)
        if (out[i].index <= 0) out[i].index = (int)i + 1;
    return out;
}

inline const Frame* find_frame(const std::vector<Frame>& frames, int index) {
    for (const Frame& f : frames)
        if (f.index == index) return &f;
    return nullptr;
}

// The offered interval nearest the one asked (0: the frame's default).
inline uint32_t pick_interval(const Frame& f, uint32_t asked) {
    if (!asked || f.intervals.empty()) return f.def_interval;
    uint32_t best = f.intervals[0];
    for (uint32_t i : f.intervals) {
        const uint64_t d = i > asked ? i - asked : asked - i;
        const uint64_t bd = best > asked ? best - asked : asked - best;
        if (d < bd) best = i;
    }
    return best;
}

// The control answered for what the host asked (null: the defaults, GET_DEF
// and the like): one format; its frame if it is one, else the first; its
// rate the nearest offered. payload: what one transfer carries - a bulk
// payload (kBulkPayload) or an isochronous interval's bytes.
inline Control answer(const std::vector<Frame>& frames, const Control* asked, uint32_t payload) {
    Control c;
    std::memset(&c, 0, sizeof(c));
    c.bmHint = 1;                               // the frame interval is fixed
    c.bFormatIndex = 1;
    c.bmFramingInfo = 3;
    c.bPreferedVersion = c.bMinVersion = c.bMaxVersion = 1;
    c.dwMaxPayloadTransferSize = payload;
    if (frames.empty()) return c;
    const Frame* f = asked ? find_frame(frames, asked->bFrameIndex) : nullptr;
    if (!f) f = &frames[0];
    c.bFrameIndex = (uint8_t)f->index;
    c.dwFrameInterval = pick_interval(*f, asked ? asked->dwFrameInterval : 0);
    c.dwMaxVideoFrameSize = f->max_buffer;
    return c;
}

// GET_MIN / GET_MAX: the first and last frame, the fastest and slowest rate.
inline Control bound(const std::vector<Frame>& frames, bool max, uint32_t payload) {
    Control c = answer(frames, nullptr, payload);
    if (frames.empty()) return c;
    const Frame& f = max ? frames.back() : frames.front();
    c.bFrameIndex = (uint8_t)f.index;
    c.dwMaxVideoFrameSize = f.max_buffer;
    if (!f.intervals.empty()) c.dwFrameInterval = max ? f.intervals.back() : f.intervals.front();
    return c;
}

// Pictures paced to the rate the host chose: due() once each interval, on a
// grid that a late picture does not shift and a long pause restarts.
struct Pacer {
    uint64_t period_us = 33333, next_us = 0;
    void set_interval(uint32_t interval) { period_us = interval ? interval / 10 : 33333; next_us = 0; }
    bool due(uint64_t now) {
        if (next_us && now < next_us) return false;
        next_us = (!next_us || now - next_us > period_us) ? now + period_us : next_us + period_us;
        return true;
    }
};

// Whether the host still reads (bulk: no STREAMOFF ever comes, f_uvc.c keeps
// the stream on until the gadget goes): a picture taken back within the
// last stall_us, or one sent so recently it may still be in flight.
struct Reader {
    uint64_t stall_us = 1500000;
    uint64_t last_back_us = 0, first_waiting_us = 0;
    void sent(uint64_t now) { if (!first_waiting_us) first_waiting_us = now; }
    void back(uint64_t now, bool still_waiting) {
        last_back_us = now;
        first_waiting_us = still_waiting ? now : 0;
    }
    // reading: pictures are worth making
    bool reading(uint64_t now) const { return !first_waiting_us || now - first_waiting_us < stall_us; }
    void reset() { last_back_us = first_waiting_us = 0; }
};

}  // namespace uvc
