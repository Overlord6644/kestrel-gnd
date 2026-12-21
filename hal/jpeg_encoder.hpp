#pragma once
// HAL: JPEG from an NV12 picture in a DMA-BUF - the USB webcam's pictures
// (uvc/screen_cam.cpp), from the screen the display controller copied back
// (display/writeback.hpp). The Rockchip boxes do it on the VEPU through MPP
// (hal/rockchip/mpp_jpeg.cpp), as Caddx's stock VRX Pro app does; the others
// get the stand-in below, which refuses, and the webcam falls back to the
// GPU's picture compressed on the CPU.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hal {

// One NV12 picture: Y from offset 0, CbCr from stride * ver_stride, in a
// DMA-BUF of size bytes.
struct Nv12Dmabuf {
    int fd = -1;
    size_t size = 0;
    int w = 0, h = 0;
    int stride = 0, ver_stride = 0;
};

class JpegEncoder {
public:
    virtual ~JpegEncoder() = default;
    // quality 1..99. out: the JPEG, replaced. False: not encoded.
    virtual bool encode(const Nv12Dmabuf& in, int quality, std::vector<uint8_t>& out) = 0;
    // The DMA-BUFs seen so far are no longer the same memory (their owner
    // freed them): imported again when next seen.
    virtual void forget_buffers() = 0;
};

class NoJpegEncoder : public JpegEncoder {
public:
    bool encode(const Nv12Dmabuf&, int, std::vector<uint8_t>&) override { return false; }
    void forget_buffers() override {}
};

}  // namespace hal
