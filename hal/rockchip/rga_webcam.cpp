#include "hal/rockchip/rga_webcam.hpp"

#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/dma-heap.h>

#include "base/time_util.h"

#ifdef USE_RGA
#include "include/rga/im2d.hpp"

namespace {
inline int rows16(int h) { return (h + 15) & ~15; }   // the encoders' ver_stride
}

bool RgaWebcam::alloc(Buf& b, size_t size) {
    release(b);
    // RGA2 addresses the first 4 GB only (rga_compositor.cpp).
    const char* heaps[] = { "/dev/dma_heap/system-uncached-dma32", "/dev/dma_heap/system-dma32",
                            "/dev/dma_heap/system" };
    for (const char* heap : heaps) {
        int hfd = open(heap, O_RDWR | O_CLOEXEC);
        if (hfd < 0) continue;
        struct dma_heap_allocation_data d = {};
        d.len = size;
        d.fd_flags = O_RDWR | O_CLOEXEC;
        const int r = ioctl(hfd, DMA_HEAP_IOCTL_ALLOC, &d);
        close(hfd);
        if (r < 0) continue;
        b.fd = (int)d.fd;
        b.size = size;
        b.rga = importbuffer_fd(b.fd, (int)size);
        if (b.rga) return true;
        close(b.fd);
        b.fd = -1;
    }
    std::printf("webcam RGA: no %zu-byte buffer\n", size);
    return false;
}

void RgaWebcam::release(Buf& b) {
    if (b.rga) releasebuffer_handle(b.rga);
    if (b.fd >= 0) close(b.fd);
    b = Buf();
}

void RgaWebcam::reset() {
    comp_.deinit();
    release(screen_);
    release(scaled_);
    sw_ = sh_ = w_ = h_ = 0;
}

bool RgaWebcam::compose(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, int screen_w, int screen_h, int w,
                        int h, hal::Nv12Dmabuf& out, uint32_t* us) {
    if (screen_w <= 0 || screen_h <= 0 || w <= 0 || h <= 0 || (w & 1) || (h & 1)) return false;
    const uint64_t t0 = get_time_us();
    if (screen_w != sw_ || screen_h != sh_) {
        reset();
        if (!alloc(screen_, (size_t)screen_w * rows16(screen_h) * 3 / 2)) return false;
        if (!comp_.init(screen_w, screen_h, {screen_.fd})) { release(screen_); return false; }
        sw_ = screen_w;
        sh_ = screen_h;
    }
    const bool scale = w != sw_ || h != sh_;
    if (scale && (w != w_ || h != h_ || !scaled_.rga)) {
        if (!alloc(scaled_, (size_t)w * rows16(h) * 3 / 2)) return false;
        w_ = w;
        h_ = h;
    }
    uint32_t cus = 0;
    if (!comp_.compose(pair, osd_fd, osd_stride, 0, &cus)) return false;
    if (scale) {
        rga_buffer_t src = wrapbuffer_handle(screen_.rga, sw_, sh_, RK_FORMAT_YCbCr_420_SP, sw_, rows16(sh_));
        rga_buffer_t dst = wrapbuffer_handle(scaled_.rga, w, h, RK_FORMAT_YCbCr_420_SP, w, rows16(h));
        const IM_STATUS st = imresize(src, dst);
        if (st != IM_STATUS_SUCCESS && st != IM_STATUS_NOERROR) {
            std::printf("webcam RGA: scaling to %dx%d failed: %s\n", w, h, imStrError(st));
            return false;
        }
    }
    const Buf& b = scale ? scaled_ : screen_;
    out.fd = b.fd;
    out.size = b.size;
    out.w = w;
    out.h = h;
    out.stride = w;
    out.ver_stride = rows16(h);
    if (us) *us = (uint32_t)(get_time_us() - t0);
    return true;
}

#else  // no RGA

bool RgaWebcam::alloc(Buf&, size_t) { return false; }
void RgaWebcam::release(Buf& b) { b = Buf(); }
void RgaWebcam::reset() {}
bool RgaWebcam::compose(const ScreenPair&, int, uint32_t, int, int, int, int, hal::Nv12Dmabuf&, uint32_t*) {
    return false;
}

#endif  // USE_RGA
