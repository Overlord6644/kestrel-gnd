#pragma once
// HAL: the USB webcam's picture (wyvern/screencam/screen_cam.cpp) rebuilt off
// the display - the decoded video where the screen shows it, the OSD over it -
// and scaled to the frame the PC chose, NV12 in a DMA-BUF of its own for the
// JPEG encoder (hal/jpeg_encoder.hpp). What Caddx's VRX Pro sends: its frames
// are its recorder's input, the decoded picture and the OSD blended by RGA,
// made JPEGs by MPP. The Rockchip boxes do it with RGA
// (hal/rockchip/rga_webcam.cpp); elsewhere there is none (null).
#include <cstdint>

#include "hal/jpeg_encoder.hpp"
#include "hal/screen_out.hpp"   // ScreenPair

namespace hal {

class WebcamComposer {
public:
    virtual ~WebcamComposer() = default;
    // pair: the picture and the screen's OSD and rectangles; osd_fd/osd_stride:
    // the OSD fb's DMA-BUF and pitch (-1: no OSD). screen_w x screen_h: the
    // screen (the OSD's size); w x h: the webcam's frame. out: the composite,
    // valid until the next call. us: the time it took.
    virtual bool compose(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, int screen_w, int screen_h,
                         int w, int h, Nv12Dmabuf& out, uint32_t* us) = 0;
    // Its buffers freed; the next compose() makes them again.
    virtual void reset() = 0;
};

}  // namespace hal
