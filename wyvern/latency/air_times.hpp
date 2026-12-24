#pragma once
// The camera's capture times, on this board's clock, from wyvern-gnd's timing
// relay (wyvern repo gnd/latency/timing_relay.c) on 127.0.0.1:5602: the
// relay already put them on CLOCK_MONOTONIC, so nothing is synchronised here.
//
// RtpLink polls fd() beside its video socket and looks each picture up by its
// RTP timestamp when the first slice comes (picture_start). The relay sends
// an early FRAME before a picture's first packet when the camera can; else
// the normal one arrives after its last packet, and a picture shown slice by
// slice is then not timed.
//
// The screens' figures go the other way too: report() sends this board's to
// the relay, which passes it to pcpilot; peer() is the latest one pcpilot
// sent (what the PC shows), drawn on the VRX's own OSD - the picture that
// goes over HDMI and the webcam.
#include <atomic>
#include <cstdint>
#include <mutex>

#include "wyvern/latency/sidecar.h"

namespace wyvern {

class AirTimes {
public:
    struct Frame {
        uint32_t ts = 0;
        uint64_t cap_us = 0;     // capture, our clock (0: not known)
        uint64_t ready_us = 0;   // the encoder done, our clock (0: not known)
        uint64_t rx_us = 0;      // its first packet at the VRX (0: not said yet)
        int32_t sync_err_us = -1;
        bool early = false;      // from an early FRAME
    };

    static AirTimes& instance();

    // Opens the socket (once; later calls are no-ops). false if it cannot.
    bool open(int port = 5602);
    int fd() const { return fd_; }
    // Reads what the relay sent; cheap when nothing is there.
    void readable();
    // Subscribes again every 2 s. Any thread may call it; RtpLink does.
    void tick(uint64_t now_us);

    // The picture with this RTP timestamp, if the relay told of it.
    bool find(uint32_t ts, Frame& out) const;

    // This board's figure, for the other screens.
    void report(const sc_report& r);
    // The latest figure from another screen (pcpilot), and when it came
    // (our clock, 0: never).
    bool peer(sc_report& r, uint64_t& at_us) const;

    // Counters, for the log: frames heard, of them early, times found.
    uint64_t heard() const { return heard_; }
    uint64_t early() const { return early_; }

private:
    AirTimes() = default;
    void put(const Frame& f);

    int fd_ = -1;
    uint64_t next_sub_ = 0;
    static constexpr int kN = 64;
    mutable std::mutex m_;
    Frame f_[kN];
    int next_ = 0;
    sc_report peer_{};
    uint64_t peer_at_ = 0;
    std::atomic<uint64_t> heard_{0}, early_{0};
};

}  // namespace wyvern
