#pragma once
// The USB webcam's picture with RGA (hal/webcam_composer.hpp): the screen
// rebuilt by the screen recorder's compositor (rga_compositor.hpp: the decoded
// picture, the OSD over it, 4.8 ms a 1080p frame) into a screen-sized buffer of
// its own, then scaled by RGA to the frame the PC chose where that is another
// size. Two buffers from the DMA heap, made for the sizes asked, kept.
#include <cstddef>
#include <cstdint>

#include "hal/rockchip/rga_compositor.hpp"
#include "hal/webcam_composer.hpp"

class RgaWebcam : public hal::WebcamComposer {
public:
    RgaWebcam() = default;
    ~RgaWebcam() override { reset(); }
    bool compose(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, int screen_w, int screen_h, int w, int h,
                 hal::Nv12Dmabuf& out, uint32_t* us) override;
    void reset() override;

private:
    struct Buf {
        int fd = -1;
        size_t size = 0;
        uint32_t rga = 0;   // its RGA handle
    };
    static bool alloc(Buf& b, size_t size);
    static void release(Buf& b);
    RgaCompositor comp_;
    Buf screen_, scaled_;
    int sw_ = 0, sh_ = 0, w_ = 0, h_ = 0;
};
