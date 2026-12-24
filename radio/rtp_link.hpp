#pragma once
// Video over a network the board already runs (OpenIPC's APFPV and WFB-ng):
// H.265 in RTP on a UDP port. The radio itself belongs to another program, so
// this link measures only what it sees: the bitrate, the pictures, the packets
// lost. The settings a radio would carry out are taken and dropped.
#include <atomic>
#include <memory>

#include "radio/link.hpp"
#include "radio/rtp_depay.hpp"
#include "radio/video_out.hpp"

namespace radio {

class Model;

class RtpLink : public Link, private VideoOut::Source {
public:
    RtpLink(Model& model, VideoCodec codec, std::shared_ptr<Vdec> vdec, std::atomic<bool>* stop, int port);

    void add_video_sink(bus::VideoSink* s) { out_.add_sink(s); }   // before run()

    void run() override;
    void apply(const Command&) override {}
    State held() const override { return State{}; }

private:
    void nal(const RtpDepay::Nal& n);
    void second(uint64_t now);

    void picture_start(uint64_t recv_us, VideoOut::PictureTiming& t) override;
    void picture_done(const VideoOut::PictureDone& d) override;
    bool ask_keyframe(const char* why) override;
    void request_keyframe() override {}

    Model& model_;
    std::atomic<bool>* stop_;
    const int port_;
    VideoOut out_;
    RtpDepay depay_;
    VideoOut::SliceHeader hdr_;

    uint32_t ts_ = 0;            // the picture being received
    bool have_ts_ = false;
    uint16_t pic_ = 0;
    int slice_ = 0;
    uint32_t fps_ = 0;

    uint64_t bytes_ = 0, pics_ = 0, last_video_us_ = 0, second_us_ = 0, asked_us_ = 0;
    uint64_t log_lost_ = 0;
    uint64_t timed_ = 0;         // pictures with their capture time, this second
    bool up_ = false;
};

}  // namespace radio
