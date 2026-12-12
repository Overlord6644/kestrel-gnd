#include "radio/rtp_depay.hpp"

namespace radio {

// Past this many packets missing it is a new stream, not loss.
static constexpr uint16_t kMaxGap = 2000;
static constexpr size_t kMaxNal = 4 * 1024 * 1024;

bool RtpDepay::packet(const uint8_t* p, size_t n, uint64_t recv_us) {
    if (n < 12 || (p[0] >> 6) != 2) return false;
    size_t at = 12 + (size_t)(p[0] & 0x0f) * 4;
    if (p[0] & 0x10) {                                  // header extension
        if (n < at + 4) return false;
        at += 4 + ((size_t)p[at + 2] << 8 | p[at + 3]) * 4;
    }
    if (p[0] & 0x20) {                                  // padding
        const size_t pad = p[n - 1];
        if (pad == 0 || pad > n) return false;
        n -= pad;
    }
    if (n < at + 3) return false;
    const bool marker = p[1] & 0x80;
    const uint16_t seq = (uint16_t)(p[2] << 8 | p[3]);
    const uint32_t ts = (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7];
    const uint32_t ssrc = (uint32_t)p[8] << 24 | (uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11];

    if (have_seq_ && ssrc == ssrc_) {
        const uint16_t step = (uint16_t)(seq - seq_);
        if (step == 0 || step > 0xffff - kMaxGap) { late_++; return true; }
        if (step != 1) {
            if (step < kMaxGap) lost_ += step - 1;
            if (fu_open_) { fu_open_ = false; broken_++; }
        }
    } else if (fu_open_) {                              // the camera restarted
        fu_open_ = false;
        broken_++;
    }
    have_seq_ = true;
    seq_ = seq;
    ssrc_ = ssrc;
    packets_++;

    const uint8_t* b = p + at;
    const size_t len = n - at;
    const int type = (b[0] >> 1) & 0x3f;
    if (type == 48) {
        for (size_t i = 2; i + 2 <= len;) {
            const size_t sz = (size_t)b[i] << 8 | b[i + 1];
            i += 2;
            if (sz < 2 || i + sz > len) break;
            sink_({b + i, sz, recv_us, ts, marker && i + sz + 2 > len});
            i += sz;
        }
        return true;
    }
    if (type != 49) {
        sink_({b, len, recv_us, ts, marker});
        return true;
    }
    if (len < 4) return true;
    const bool start = b[2] & 0x80, end = b[2] & 0x40;
    if (start) {
        if (fu_open_) broken_++;                        // its end never came
        fu_.clear();
        fu_.push_back((uint8_t)((b[0] & 0x81) | (b[2] & 0x3f) << 1));
        fu_.push_back(b[1]);
        fu_open_ = true;
        fu_recv_us_ = recv_us;
        fu_ts_ = ts;
    } else if (!fu_open_ || ts != fu_ts_) {
        return true;                                    // its start was lost
    }
    if (fu_.size() + len > kMaxNal) { fu_open_ = false; broken_++; return true; }
    fu_.insert(fu_.end(), b + 3, b + len);
    if (end) {
        fu_open_ = false;
        sink_({fu_.data(), fu_.size(), fu_recv_us_, ts, marker});
    }
    return true;
}

}  // namespace radio
