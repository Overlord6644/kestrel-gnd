#include "hal/rockchip/mpp_jpeg.hpp"

// The VEPU's JPEG, configured as MPP's own mpi_enc_test does it: a fixed
// quality factor, no rate control. The input is imported from the caller's
// DMA-BUF once (no copy); the output goes into a buffer of ours (a packet
// MPP is told to write into, KEY_OUTPUT_PACKET), copied out after.
//
// The input's ver_stride is the height rounded up to 16 (display/writeback.hpp
// allocates so): the encoder reads whole 16-row blocks, and a buffer cut at
// the picture's last row would be read past its end.

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "base/time_util.h"

#include <rockchip/rk_mpi.h>

MppJpegEncoder::~MppJpegEncoder() { teardown(); }

void MppJpegEncoder::forget_buffers() {
    for (auto& b : imported_) mpp_buffer_put((MppBuffer)b.second);
    imported_.clear();
}

void MppJpegEncoder::teardown() {
    forget_buffers();
    if (out_buf_) { mpp_buffer_put((MppBuffer)out_buf_); out_buf_ = nullptr; }
    if (out_grp_) { mpp_buffer_group_put((MppBufferGroup)out_grp_); out_grp_ = nullptr; }
    if (ctx_) { mpp_destroy((MppCtx)ctx_); ctx_ = nullptr; }
    mpi_ = nullptr;
    w_ = h_ = stride_ = vs_ = quality_ = 0;
}

bool MppJpegEncoder::setup(const hal::Nv12Dmabuf& in, int quality) {
    teardown();
    MppCtx ctx = nullptr;
    MppApi* mpi = nullptr;
    if (mpp_create(&ctx, &mpi)) {
        std::printf("MppJpeg: mpp_create failed\n");
        return false;
    }
    if (mpp_init(ctx, MPP_CTX_ENC, MPP_VIDEO_CodingMJPEG)) {
        std::printf("MppJpeg: mpp_init(ENC, MJPEG) failed\n");
        mpp_destroy(ctx);
        return false;
    }
    MppEncCfg cfg = nullptr;
    if (mpp_enc_cfg_init(&cfg)) {
        mpp_destroy(ctx);
        return false;
    }
    mpp_enc_cfg_set_s32(cfg, "prep:width", in.w);
    mpp_enc_cfg_set_s32(cfg, "prep:height", in.h);
    mpp_enc_cfg_set_s32(cfg, "prep:hor_stride", in.stride);
    mpp_enc_cfg_set_s32(cfg, "prep:ver_stride", in.ver_stride);
    mpp_enc_cfg_set_s32(cfg, "prep:format", MPP_FMT_YUV420SP);
    mpp_enc_cfg_set_s32(cfg, "rc:mode", MPP_ENC_RC_MODE_FIXQP);
    // the rate fields are checked even with no rate control
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", 30);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denorm", 1);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_out_flex", 0);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", 30);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denorm", 1);
    mpp_enc_cfg_set_s32(cfg, "codec:type", MPP_VIDEO_CodingMJPEG);
    mpp_enc_cfg_set_s32(cfg, "jpeg:q_factor", quality);
    mpp_enc_cfg_set_s32(cfg, "jpeg:qf_max", quality);
    mpp_enc_cfg_set_s32(cfg, "jpeg:qf_min", quality);
    const MPP_RET ret = mpi->control(ctx, MPP_ENC_SET_CFG, cfg);
    mpp_enc_cfg_deinit(cfg);
    if (ret) {
        std::printf("MppJpeg: MPP_ENC_SET_CFG failed (%d)\n", ret);
        mpp_destroy(ctx);
        return false;
    }
    // Room for any JPEG of it: at quality 99 a screen of noise stays under
    // a byte a pixel (the NV12 itself is 1.5).
    //
    // CPU-cached: the JPEG is copied out of it by the CPU, and a read of
    // uncached memory on the A55 is slow (MPP's DRM buffers are uncached
    // unless asked, osal/allocator/allocator_drm.c); synced before each read.
    // KESTREL_JPEG_UNCACHED=1: as before, to compare.
    MppBufferGroup grp = nullptr;
    MppBuffer buf = nullptr;
    const size_t size = (size_t)in.stride * in.ver_stride + 4096;
    const char* unc = getenv("KESTREL_JPEG_UNCACHED");
    bool cached = !(unc && atoi(unc));
    if (cached && (mpp_buffer_group_get_internal(&grp, (MppBufferType)(MPP_BUFFER_TYPE_DRM | MPP_BUFFER_FLAGS_CACHABLE)) ||
                   mpp_buffer_get(grp, &buf, size))) {
        if (grp) mpp_buffer_group_put(grp);
        grp = nullptr;
        buf = nullptr;
        cached = false;
    }
    if (!buf && (mpp_buffer_group_get_internal(&grp, MPP_BUFFER_TYPE_DRM) ||
                 mpp_buffer_get(grp, &buf, size))) {
        std::printf("MppJpeg: output buffer refused\n");
        if (grp) mpp_buffer_group_put(grp);
        mpp_destroy(ctx);
        return false;
    }
    cached_ = cached;
    ctx_ = ctx;
    mpi_ = mpi;
    out_grp_ = grp;
    out_buf_ = buf;
    out_size_ = size;
    w_ = in.w;
    h_ = in.h;
    stride_ = in.stride;
    vs_ = in.ver_stride;
    quality_ = quality;
    std::printf("MppJpeg: %dx%d (stride %d, %d rows), quality %d, output buffer %s\n", w_, h_, stride_, vs_,
                quality_, cached_ ? "cached" : "uncached");
    return true;
}

bool MppJpegEncoder::encode(const hal::Nv12Dmabuf& in, int quality, std::vector<uint8_t>& out) {
    if (in.fd < 0 || in.w <= 0 || in.h <= 0 || (in.stride & 15) || in.ver_stride < ((in.h + 15) & ~15) ||
        in.size < (size_t)in.stride * in.ver_stride * 3 / 2)
        return false;                           // would be read past its end
    if (!ctx_ || in.w != w_ || in.h != h_ || in.stride != stride_ || in.ver_stride != vs_ || quality != quality_)
        if (!setup(in, quality)) return false;
    MppApi* mpi = (MppApi*)mpi_;
    MppCtx ctx = (MppCtx)ctx_;

    MppBuffer src = nullptr;
    auto it = imported_.find(in.fd);
    if (it != imported_.end()) src = (MppBuffer)it->second;
    else {
        MppBufferInfo info;
        std::memset(&info, 0, sizeof(info));
        info.type = MPP_BUFFER_TYPE_EXT_DMA;
        info.fd = in.fd;
        info.size = in.size;
        if (mpp_buffer_import(&src, &info)) {
            if (failures_++ < 4) std::printf("MppJpeg: DMA-BUF %d not imported\n", in.fd);
            return false;
        }
        imported_[in.fd] = src;
    }

    MppFrame frame = nullptr;
    MppPacket packet = nullptr;
    if (mpp_frame_init(&frame)) return false;
    mpp_frame_set_width(frame, in.w);
    mpp_frame_set_height(frame, in.h);
    mpp_frame_set_hor_stride(frame, in.stride);
    mpp_frame_set_ver_stride(frame, in.ver_stride);
    mpp_frame_set_fmt(frame, MPP_FMT_YUV420SP);
    mpp_frame_set_buffer(frame, src);
    mpp_frame_set_eos(frame, 0);
    mpp_packet_init_with_buffer(&packet, (MppBuffer)out_buf_);
    mpp_packet_set_length(packet, 0);
    mpp_meta_set_packet(mpp_frame_get_meta(frame), KEY_OUTPUT_PACKET, packet);

    bool ok = false;
    const uint64_t t0 = get_time_us();
    if (!mpi->encode_put_frame(ctx, frame)) {
        MppPacket got = nullptr;
        if (!mpi->encode_get_packet(ctx, &got) && got) {
            const uint64_t t1 = get_time_us();
            const size_t len = mpp_packet_get_length(got);
            const uint8_t* p = (const uint8_t*)mpp_packet_get_pos(got);
            if (len && p && len <= out_size_) {
                // What the VEPU wrote, seen through the cache: synced first.
                if (cached_) mpp_buffer_sync_partial_begin((MppBuffer)out_buf_, 0, (RK_U32)len);
                out.assign(p, p + len);
                if (cached_) mpp_buffer_sync_partial_end((MppBuffer)out_buf_, 0, (RK_U32)len);
                ok = true;
                const uint64_t t2 = get_time_us();
                n_++;
                hw_us_ += t1 - t0;
                copy_us_ += t2 - t1;
                bytes_ += len;
                if (t2 >= said_) {
                    if (said_ && n_)
                        std::printf("MppJpeg: 5 s: %u JPEGs %dx%d, VEPU %.1f ms, copy %.2f ms, %.0f kB each\n", n_,
                                    w_, h_, hw_us_ / 1000.0 / n_, copy_us_ / 1000.0 / n_, bytes_ / 1000.0 / n_);
                    said_ = t2 + 5000000;
                    n_ = 0;
                    hw_us_ = copy_us_ = bytes_ = 0;
                }
            }
            if (got != packet) mpp_packet_deinit(&got);
        }
    }
    mpp_frame_deinit(&frame);
    mpp_packet_deinit(&packet);
    if (!ok && failures_++ < 4) std::printf("MppJpeg: %dx%d not encoded\n", in.w, in.h);
    return ok;
}
