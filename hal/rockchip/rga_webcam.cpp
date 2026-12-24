#include "hal/rockchip/rga_webcam.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>

#include "base/time_util.h"
#include "hal/picture.hpp"

#ifdef USE_RGA
#include "include/rga/im2d.hpp"

namespace {
inline int rows16(int h) { return (h + 15) & ~15; }   // the encoders' ver_stride
inline int even(int v) { return v & ~1; }
inline bool ok(IM_STATUS st) { return st == IM_STATUS_SUCCESS || st == IM_STATUS_NOERROR; }
}

bool RgaWebcam::alloc(Buf& b, size_t size) {
    release(b);
    // RGA2 addresses the first 4 GB only (rga_compositor.cpp): the dma32
    // heaps first, where there are.
    std::string asked;
    if (const char* e = getenv("KESTREL_WEBCAM_HEAP")) asked = std::string("/dev/dma_heap/") + e;
    const char* heaps[] = { asked.c_str(), "/dev/dma_heap/system-uncached-dma32", "/dev/dma_heap/system-dma32",
                            "/dev/dma_heap/system-uncached", "/dev/dma_heap/system" };
    for (const char* heap : heaps) {
        if (!*heap) continue;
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
        if (b.rga) {
            static bool said;
            if (!said) { std::printf("webcam RGA: buffers from %s\n", heap); said = true; }
            return true;
        }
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

void RgaWebcam::forget_imports() {
    for (auto& d : dec_) releasebuffer_handle(d.second);
    dec_.clear();
    for (auto& o : osd_imp_) releasebuffer_handle(o.second);
    osd_imp_.clear();
}

void RgaWebcam::reset() {
    comp_.deinit();
    comp_ready_ = false;
    release(screen_);
    release(video_);
    release(osd_);
    release(out_);
    forget_imports();
    sw_ = sh_ = w_ = h_ = 0;
    vx_ = vy_ = vw_ = vh_ = -1;
    osd_fb_ = 0;
    osd_gen_ = 0;
    osd_ok_ = false;
}

// As RgaCompositor::import_decoded: once each, all again with a new epoch.
uint32_t RgaWebcam::import_decoded(const DecodedUnit& du) {
    if (du.buf_epoch != dec_epoch_) {
        for (auto& d : dec_) releasebuffer_handle(d.second);
        dec_.clear();
        dec_epoch_ = du.buf_epoch;
    }
    const auto key = std::make_pair(du.buf_epoch, du.prime_fd);
    auto it = dec_.find(key);
    if (it != dec_.end()) return it->second;
    const uint32_t ver_stride = du.pitches[0] ? du.offsets[1] / du.pitches[0] : du.height;
    const uint32_t h = importbuffer_fd(du.prime_fd, (int)(du.pitches[0] * ver_stride * 3 / 2));
    if (h) dec_[key] = h;
    return h;
}

uint32_t RgaWebcam::import_osd(int fd, uint32_t stride) {
    auto it = osd_imp_.find(fd);
    if (it != osd_imp_.end()) return it->second;
    const uint32_t h = importbuffer_fd(fd, (int)(stride * sh_));
    if (h) osd_imp_[fd] = h;
    return h;
}

bool RgaWebcam::screen_size(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, hal::Nv12Dmabuf& out) {
    if (!comp_ready_) {
        if (!alloc(screen_, (size_t)sw_ * rows16(sh_) * 3 / 2)) return false;
        if (!comp_.init(sw_, sh_, {screen_.fd})) { release(screen_); return false; }
        comp_ready_ = true;
    }
    uint32_t cus = 0;
    if (!comp_.compose(pair, osd_fd, osd_stride, 0, &cus)) return false;
    us_blend_ += cus;
    out.fd = screen_.fd;
    out.size = screen_.size;
    return true;
}

bool RgaWebcam::other_size(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, hal::Nv12Dmabuf& out) {
    const size_t nv12 = (size_t)w_ * rows16(h_) * 3 / 2;
    if (!video_.rga && !alloc(video_, nv12)) return false;
    if (!out_.rga && !alloc(out_, nv12)) return false;
    const DecodedUnit* du = pair.video.get();
    if (!du) return false;

    // The picture, where the screen shows it, at the frame's scale.
    uint64_t t0 = get_time_us();
    const int vx = even(pair.vx * w_ / sw_), vy = even(pair.vy * h_ / sh_);
    const int vw = even(pair.vw * w_ / sw_), vh = even(pair.vh * h_ / sh_);
    if (vw <= 0 || vh <= 0 || vx < 0 || vy < 0 || vx + vw > w_ || vy + vh > h_) return false;
    if (vx != vx_ || vy != vy_ || vw != vw_ || vh != vh_) {
        // Black round it (full range, as the screen recorder's): Y 0, CbCr 128.
        if (vx || vy || vw != w_ || vh != h_) {
            void* p = mmap(nullptr, video_.size, PROT_READ | PROT_WRITE, MAP_SHARED, video_.fd, 0);
            if (p == MAP_FAILED) return false;
            struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE };
            ioctl(video_.fd, DMA_BUF_IOCTL_SYNC, &s);
            memset(p, 0, (size_t)w_ * rows16(h_));
            memset((uint8_t*)p + (size_t)w_ * rows16(h_), 128, (size_t)w_ * rows16(h_) / 2);
            s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
            ioctl(video_.fd, DMA_BUF_IOCTL_SYNC, &s);
            munmap(p, video_.size);
        }
        vx_ = vx; vy_ = vy; vw_ = vw; vh_ = vh;
    }
    const bool fills = vx == 0 && vy == 0 && vw == w_ && vh == h_;
    const uint32_t dh = import_decoded(*du);
    if (!dh) { std::printf("webcam RGA: cannot import decoded picture fd %d\n", du->prime_fd); return false; }
    const int ver_stride = du->pitches[0] ? (int)(du->offsets[1] / du->pitches[0]) : (int)du->height;
    rga_buffer_t pic = wrapbuffer_handle(dh, (int)du->width, (int)du->height, RK_FORMAT_YCbCr_420_SP,
                                         (int)du->pitches[0], ver_stride);
    rga_buffer_t vid = wrapbuffer_handle(video_.rga, w_, h_, RK_FORMAT_YCbCr_420_SP, w_, rows16(h_));
    const bool part = pair.sw > 0 && pair.sh > 0 && pair.sx >= 0 && pair.sy >= 0 &&
                      pair.sx + pair.sw <= (int)du->width && pair.sy + pair.sh <= (int)du->height;
    const im_rect sr = part ? im_rect{pair.sx, pair.sy, pair.sw, pair.sh}
                            : im_rect{0, 0, (int)du->width, (int)du->height};
    const im_rect dr = {vx, vy, vw, vh};
    rga_buffer_t none = {};
    const im_rect nr = {};
    IM_STATUS st;
    // The picture fills the frame and there is an OSD: scaled and blended in
    // one pass (RGA2 scales the source; only the OSD, its second source,
    // must be the frame's size) - one 1080p read instead of a 1080p scale
    // and a 720p blend. Done in two where RGA turns that down.
    const bool one_pass = fills && osd_fd >= 0 && !one_pass_refused_;
    uint64_t t1 = t0;
    if (!one_pass) {
        st = improcess(pic, vid, none, sr, dr, nr, IM_SYNC);
        if (!ok(st)) { std::printf("webcam RGA: scaling the picture failed: %s\n", imStrError(st)); return false; }
        t1 = get_time_us();
        us_video_ += t1 - t0;
    }

    // The OSD at the frame's scale, again only when it changed.
    if (osd_fd < 0) {
        out.fd = video_.fd;
        out.size = video_.size;
        return true;
    }
    if (!osd_.rga && !alloc(osd_, (size_t)w_ * h_ * 4)) return false;
    rga_buffer_t osd = wrapbuffer_handle(osd_.rga, w_, h_, RK_FORMAT_BGRA_8888, w_, h_);
    if (!osd_ok_ || pair.osd_fb != osd_fb_ || pair.osd_gen != osd_gen_) {
        const uint32_t oh = import_osd(osd_fd, osd_stride);
        if (!oh) { std::printf("webcam RGA: cannot import OSD buffer fd %d\n", osd_fd); return false; }
        rga_buffer_t src = wrapbuffer_handle(oh, sw_, sh_, RK_FORMAT_BGRA_8888, (int)(osd_stride / 4), sh_);
        st = imresize(src, osd);
        if (!ok(st)) { std::printf("webcam RGA: scaling the OSD failed: %s\n", imStrError(st)); return false; }
        osd_fb_ = pair.osd_fb;
        osd_gen_ = pair.osd_gen;
        osd_ok_ = true;
        n_osd_++;
    }
    const uint64_t t2 = get_time_us();
    us_osd_ += t2 - t1;
    if (one_pass) {
        rga_buffer_t dst = wrapbuffer_handle(out_.rga, w_, h_, RK_FORMAT_YCbCr_420_SP, w_, rows16(h_));
        const im_rect full = {0, 0, w_, h_};
        st = improcess(pic, dst, osd, sr, full, full, IM_ALPHA_BLEND_DST_OVER | IM_SYNC);
        if (ok(st)) {
            us_blend_ += get_time_us() - t2;
            n_one_++;
            out.fd = out_.fd;
            out.size = out_.size;
            return true;
        }
        std::printf("webcam RGA: scaling and blending in one pass refused (%s): in two from now on\n",
                    imStrError(st));
        one_pass_refused_ = true;
        st = improcess(pic, vid, none, sr, dr, nr, IM_SYNC);
        if (!ok(st)) { std::printf("webcam RGA: scaling the picture failed: %s\n", imStrError(st)); return false; }
    }

    // The OSD over the picture (rga_compositor.cpp: premultiplied, dst over).
    rga_buffer_t dst = wrapbuffer_handle(out_.rga, w_, h_, RK_FORMAT_YCbCr_420_SP, w_, rows16(h_));
    const im_rect full = {0, 0, w_, h_};
    st = improcess(vid, dst, osd, full, full, full, IM_ALPHA_BLEND_DST_OVER | IM_SYNC);
    if (!ok(st)) { std::printf("webcam RGA: blending the OSD failed: %s\n", imStrError(st)); return false; }
    us_blend_ += get_time_us() - t2;
    out.fd = out_.fd;
    out.size = out_.size;
    return true;
}

bool RgaWebcam::compose(const ScreenPair& pair, int osd_fd, uint32_t osd_stride, int screen_w, int screen_h, int w,
                        int h, hal::Nv12Dmabuf& out, uint32_t* us) {
    if (screen_w <= 0 || screen_h <= 0 || w <= 0 || h <= 0 || (w & 1) || (h & 1)) return false;
    const uint64_t t0 = get_time_us();
    if (screen_w != sw_ || screen_h != sh_ || w != w_ || h != h_) {
        reset();
        sw_ = screen_w; sh_ = screen_h; w_ = w; h_ = h;
    }
    const bool same = w_ == sw_ && h_ == sh_;
    if (!(same ? screen_size(pair, osd_fd, osd_stride, out) : other_size(pair, osd_fd, osd_stride, out)))
        return false;
    out.w = w_;
    out.h = h_;
    out.stride = w_;
    out.ver_stride = rows16(h_);
    const uint64_t t = get_time_us();
    if (us) *us = (uint32_t)(t - t0);
    n_++;
    if (t >= said_) {
        if (said_ && n_ && !same)
            std::printf("webcam RGA: %dx%d, per picture: picture %.1f ms, OSD %.1f ms (scaled %u times), blend %.1f ms"
                        " (%u of %u in one pass)\n",
                        w_, h_, us_video_ / 1000.0 / n_, us_osd_ / 1000.0 / n_, n_osd_, us_blend_ / 1000.0 / n_,
                        n_one_, n_);
        said_ = t + 5000000;
        n_ = n_osd_ = n_one_ = 0;
        us_video_ = us_osd_ = us_blend_ = 0;
    }
    return true;
}

#else  // no RGA

bool RgaWebcam::alloc(Buf&, size_t) { return false; }
void RgaWebcam::release(Buf& b) { b = Buf(); }
void RgaWebcam::forget_imports() {}
void RgaWebcam::reset() {}
uint32_t RgaWebcam::import_decoded(const DecodedUnit&) { return 0; }
uint32_t RgaWebcam::import_osd(int, uint32_t) { return 0; }
bool RgaWebcam::screen_size(const ScreenPair&, int, uint32_t, hal::Nv12Dmabuf&) { return false; }
bool RgaWebcam::other_size(const ScreenPair&, int, uint32_t, hal::Nv12Dmabuf&) { return false; }
bool RgaWebcam::compose(const ScreenPair&, int, uint32_t, int, int, int, int, hal::Nv12Dmabuf&, uint32_t*) {
    return false;
}

#endif  // USE_RGA
