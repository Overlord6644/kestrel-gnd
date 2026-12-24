#pragma once
// The USB webcam's picture with RGA (hal/webcam_composer.hpp).
//
// The screen's own size (1080p on a 1080p screen): the screen recorder's
// compositor (rga_compositor.hpp: the decoded picture, the OSD over it) into
// a buffer of its own.
//
// Another size (720p): made at that size, not at the screen's and scaled
// after - the 1080p blend read the screen-sized OSD (8 MB) for every picture,
// 16.5 ms a picture with the VEPU beside it, the webcam's limit (~49 fps at
// 720p with 90 fps video). Here the OSD is scaled once each time it changes
// (far less often than 90 times a second) and kept, and the picture scaled
// and the OSD blended over it in one RGA pass where the picture fills the
// frame (RGA2 scales the first source; the second, the OSD, must be the
// frame's size: librga im2d_impl.cpp, the kernel's rga2_reg_info.c), else
// scaled into its place first and blended after. RGA2 does 2 pixels a
// clock at 300 MHz: one 1080p read ~4.5 ms (Rockchip_FAQ_RGA Q1.1).
//
// Buffers from the DMA heap (KESTREL_WEBCAM_HEAP: one heap's name under
// /dev/dma_heap, to try another), made for the sizes asked, kept.
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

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
    bool screen_size(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, hal::Nv12Dmabuf& out);
    bool other_size(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, hal::Nv12Dmabuf& out);
    uint32_t import_decoded(const DecodedUnit& du);
    uint32_t import_osd(int fd, uint32_t stride);
    void forget_imports();

    RgaCompositor comp_;          // the screen's size
    Buf screen_;
    Buf video_, osd_, out_;       // another size: the picture, the OSD scaled, the blend
    int sw_ = 0, sh_ = 0, w_ = 0, h_ = 0;
    bool comp_ready_ = false;
    // What video_ and osd_ hold, so that only what changed is done again.
    int vx_ = -1, vy_ = -1, vw_ = -1, vh_ = -1;
    uint32_t osd_fb_ = 0;
    uint64_t osd_gen_ = 0;
    bool osd_ok_ = false;
    std::map<std::pair<uint32_t, int>, uint32_t> dec_;   // (epoch, fd) -> handle
    uint32_t dec_epoch_ = 0;
    std::map<int, uint32_t> osd_imp_;                     // OSD fb DMA-BUF -> handle
    // Time spent, for the log (KESTREL: screen-cam's 5 s line).
    unsigned n_ = 0, n_osd_ = 0, n_one_ = 0;
    bool one_pass_refused_ = false;   // RGA turned down scaling and blending at once
    uint64_t us_video_ = 0, us_osd_ = 0, us_blend_ = 0, said_ = 0;
};
