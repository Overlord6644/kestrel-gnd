#pragma once
// The screen as the display controller sends it out - video, HUD and all -
// copied into memory by the controller itself: the writeback connector of
// the RK356x's VOP2 (rockchip_drm_vop2.c, rk3568_vop_wb_data). It is how
// Caddx's stock VRX Pro app feeds its USB webcam (ar_ldy_gnd: wbc_init,
// WRITEBACK_FB_ID / WRITEBACK_OUT_FENCE_PTR, then MPP's JPEG encoder). The
// GPU reads nothing back and nothing is copied: the VOP writes NV12 as it
// scans out, one picture a commit that asks for one.
//
// What the VOP can write (vop2_wb_encoder_atomic_check): NV12, ARGB8888,
// BGR888 or RGB565; at most 1920x1080; as wide as the screen or narrower
// (scaled down), as tall as it or half of it - nothing in between.
//
// The buffers are the display's (dumb buffers, exported as DMA-BUFs for an
// encoder to read); each picture is taken by the one consumer (take()) and
// given back (release()). A commit with no free buffer captures nothing.
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

struct _drmModeAtomicReq;

namespace display {

// Which buffer each capture goes into, apart from the device (host test:
// tools/test/writeback_ring_test.cpp).
//   Free -> Attached (named in a commit) -> Writing (the commit went; the
//   VOP writes it at the next refresh) -> Ready (its fence signalled) ->
//   Held (the consumer's) -> Free.
struct WbRing {
    enum State : uint8_t { Free, Attached, Writing, Ready, Held };
    struct Slot {
        State st = Free;
        int32_t fence = -1;                     // the commit's out-fence (the kernel writes it)
        uint64_t seq = 0;                       // the order the commits went in
    };
    std::vector<Slot> slots;
    uint64_t seq = 0;
    int attached = -1;                          // the slot of the commit being made
    // A capture asked for (arm()): only the next commit after it carries
    // one. A capture costs the live picture (a51e52e: on the VRX Pro's 5.10
    // kernel a commit carrying one held the CRTC into the next frame, and
    // 8-37% of the video's flips were refused) - so not every commit, only
    // as often as the webcam takes pictures.
    bool armed = false;

    explicit WbRing(int n = 0) : slots((size_t)n) {}

    void arm() { armed = true; }
    // The slot the next commit captures into, -1 if no capture is asked
    // for, none is free, or a commit is already being made (another thread's).
    int attach() {
        if (attached >= 0 || !armed) return -1;
        for (size_t i = 0; i < slots.size(); i++)
            if (slots[i].st == Free) {
                slots[i].st = Attached;
                slots[i].fence = -1;
                attached = (int)i;
                armed = false;
                return attached;
            }
        return -1;
    }
    // That commit went (ok) or was refused (asked for again: the next one).
    void committed(bool ok) {
        if (attached < 0) return;
        Slot& s = slots[(size_t)attached];
        s.st = ok ? Writing : Free;
        if (ok) s.seq = ++seq;
        else armed = true;
        attached = -1;
    }
    void written(int i) {
        if (i >= 0 && i < (int)slots.size() && slots[(size_t)i].st == Writing) slots[(size_t)i].st = Ready;
    }
    // The newest written picture, now the consumer's; older written ones are
    // stale and go back. -1 if none is written yet.
    int take() {
        int best = -1;
        for (size_t i = 0; i < slots.size(); i++)
            if (slots[i].st == Ready && (best < 0 || slots[i].seq > slots[(size_t)best].seq)) best = (int)i;
        if (best < 0) return -1;
        for (size_t i = 0; i < slots.size(); i++)
            if ((int)i != best && slots[i].st == Ready) slots[i].st = Free;
        slots[(size_t)best].st = Held;
        return best;
    }
    void release(int i) {
        if (i >= 0 && i < (int)slots.size() && slots[(size_t)i].st == Held) slots[(size_t)i].st = Free;
    }
    bool any(State st) const {
        for (const Slot& s : slots)
            if (s.st == st) return true;
        return false;
    }
};

// Whether the VOP writes w x h from a screen of sw x sh (the check above).
inline bool writeback_fits(int w, int h, int sw, int sh) {
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return false;
    if (w > 1920 || h > 1080 || (w & 1) || (h & 1)) return false;
    return w <= sw && (h == sh || h == sh / 2);
}

class Writeback {
public:
    // One captured picture: NV12, its planes in one DMA-BUF (Y at 0, CbCr at
    // stride * ver_stride), ver_stride the height rounded up to 16 rows so a
    // JPEG/H.264 encoder reading whole 16-row blocks stays inside it.
    struct Picture {
        int index = -1;
        int fd = -1;                            // the buffer's DMA-BUF (the display's: not closed)
        int w = 0, h = 0, stride = 0, ver_stride = 0;
        size_t size = 0;
        uint64_t seq = 0;
    };

    ~Writeback();
    // The device's writeback connector for this CRTC. False: none (another
    // SoC, a kernel without it) - capture is then unavailable.
    bool probe(int drm_fd, uint32_t crtc_id);
    bool available() const { return conn_id_ != 0; }
    bool can(int w, int h, int screen_w, int screen_h) const {
        return available() && nv12_ && writeback_fits(w, h, screen_w, screen_h);
    }

    // Buffers for w x h, and the connector put on the CRTC (a commit of its
    // own, blocking; the caller keeps it from the display's other commits).
    bool start(int w, int h, int buffers = 3);
    // The connector off the CRTC, the buffers freed - after the consumer gave
    // every picture back.
    void stop();
    bool running() const { return running_; }
    int width() const { return w_; }
    int height() const { return h_; }

    // The display's commits (any of its threads): attach() before one, to
    // capture what it puts up, committed() after it.
    void attach(_drmModeAtomicReq* req);
    void committed(bool ok);

    // The consumer: a capture asked of the next commit, then the newest
    // picture written, waiting up to timeout_ms. A screen with nothing
    // changing commits nothing: none comes, and the last one stays good.
    void arm();
    bool take(Picture& p, int timeout_ms);
    void release(const Picture& p);

private:
    struct Buf { uint32_t handle = 0, fb = 0; int fd = -1; uint32_t stride = 0; size_t size = 0; };
    bool connect(bool on);
    void free_buffers();

    int drm_ = -1;
    uint32_t crtc_ = 0, conn_id_ = 0;
    uint32_t prop_crtc_ = 0, prop_fb_ = 0, prop_fence_ = 0;
    bool nv12_ = false;
    bool running_ = false;
    int w_ = 0, h_ = 0, vs_ = 0;
    std::vector<Buf> bufs_;
    std::mutex m_;
    std::condition_variable cv_;
    WbRing ring_;
    uint64_t captures_ = 0, misses_ = 0;
};

}  // namespace display
