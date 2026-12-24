#pragma once
// JPEG on the RK356x's VEPU through Rockchip MPP (hal/jpeg_encoder.hpp).
#include <map>
#include "hal/jpeg_encoder.hpp"

class MppJpegEncoder : public hal::JpegEncoder {
public:
    ~MppJpegEncoder() override;
    bool encode(const hal::Nv12Dmabuf& in, int quality, std::vector<uint8_t>& out) override;
    void forget_buffers() override;

private:
    bool setup(const hal::Nv12Dmabuf& in, int quality);
    void teardown();

    void* ctx_ = nullptr;                       // MppCtx
    void* mpi_ = nullptr;                       // MppApi*
    void* out_buf_ = nullptr;                   // MppBuffer the JPEG is written into
    void* out_grp_ = nullptr;                   // MppBufferGroup of it
    size_t out_size_ = 0;
    int w_ = 0, h_ = 0, stride_ = 0, vs_ = 0, quality_ = 0;
    std::map<int, void*> imported_;             // DMA-BUF fd -> MppBuffer
    unsigned failures_ = 0;
    bool cached_ = false;                // the output buffer CPU-cached (synced before it is read)
    // Time spent, for the log every 5 s: the VEPU (put + get), the copy out.
    unsigned n_ = 0;
    uint64_t hw_us_ = 0, copy_us_ = 0, bytes_ = 0, said_ = 0;
};
