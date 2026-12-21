#pragma once
// RTP H.265 (RFC 7798) into NALs: single NALs, aggregation packets (type 48)
// and fragmentation units (49). A fragmented NAL with a packet missing is
// dropped whole; the gap is counted. No sockets and no clock here: packets in,
// NALs out, so it is tested with bytes (tools/test/rtp_depay_test.cpp).
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace radio {

class RtpDepay {
public:
    struct Nal {
        const uint8_t* data;
        size_t len;
        uint64_t recv_us;   // when its first packet came
        uint32_t ts;        // RTP timestamp, 90 kHz: one value a picture
        bool last;          // the packet that ends the picture (the marker bit) ended it
    };
    using Sink = std::function<void(const Nal&)>;

    explicit RtpDepay(Sink sink) : sink_(std::move(sink)) {}

    // One datagram. False: not an RTP packet this reads.
    bool packet(const uint8_t* p, size_t n, uint64_t recv_us);

    uint64_t packets() const { return packets_; }
    uint64_t lost() const { return lost_; }
    uint64_t late() const { return late_; }          // came after a newer one, or twice
    uint64_t broken_nals() const { return broken_; }

private:
    Sink sink_;
    std::vector<uint8_t> fu_;
    bool fu_open_ = false;
    uint64_t fu_recv_us_ = 0;
    uint32_t fu_ts_ = 0;
    bool have_seq_ = false;
    uint16_t seq_ = 0;
    uint32_t ssrc_ = 0;
    uint64_t packets_ = 0, lost_ = 0, late_ = 0, broken_ = 0;
};

}  // namespace radio
