#include "display/writeback.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#ifndef DRM_CLIENT_CAP_WRITEBACK_CONNECTORS
#define DRM_CLIENT_CAP_WRITEBACK_CONNECTORS 5
#endif
#ifndef DRM_MODE_CONNECTOR_WRITEBACK
#define DRM_MODE_CONNECTOR_WRITEBACK 18
#endif

namespace display {

namespace {

uint32_t prop_id(int fd, uint32_t obj, uint32_t type, const char* name, uint64_t* value = nullptr,
                 uint32_t* blob = nullptr) {
    drmModeObjectProperties* props = drmModeObjectGetProperties(fd, obj, type);
    if (!props) return 0;
    uint32_t id = 0;
    for (uint32_t i = 0; i < props->count_props && !id; i++) {
        drmModePropertyRes* p = drmModeGetProperty(fd, props->props[i]);
        if (!p) continue;
        if (!std::strcmp(p->name, name)) {
            id = p->prop_id;
            if (value) *value = props->prop_values[i];
            if (blob && (p->flags & DRM_MODE_PROP_BLOB)) *blob = (uint32_t)props->prop_values[i];
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return id;
}

}  // namespace

Writeback::~Writeback() { stop(); }

bool Writeback::probe(int drm_fd, uint32_t crtc_id) {
    drm_ = drm_fd;
    crtc_ = crtc_id;
    conn_id_ = 0;
    // Asked for here only: modeset_output_create (kms/drm.c) passes over a
    // writeback connector should one be listed after this.
    if (drmSetClientCap(drm_fd, DRM_CLIENT_CAP_WRITEBACK_CONNECTORS, 1)) {
        std::printf("writeback: the kernel lists no writeback connectors (%s)\n", std::strerror(errno));
        return false;
    }
    drmModeRes* res = drmModeGetResources(drm_fd);
    if (!res) return false;
    int crtc_index = -1;
    for (int i = 0; i < res->count_crtcs; i++)
        if (res->crtcs[i] == crtc_id) crtc_index = i;
    for (int i = 0; i < res->count_connectors && !conn_id_ && crtc_index >= 0; i++) {
        drmModeConnector* c = drmModeGetConnector(drm_fd, res->connectors[i]);
        if (!c) continue;
        if (c->connector_type == DRM_MODE_CONNECTOR_WRITEBACK) {
            uint32_t crtcs = 0;
            for (int e = 0; e < c->count_encoders; e++) {
                drmModeEncoder* enc = drmModeGetEncoder(drm_fd, c->encoders[e]);
                if (enc) { crtcs |= enc->possible_crtcs; drmModeFreeEncoder(enc); }
            }
            if (crtcs & (1u << crtc_index)) conn_id_ = c->connector_id;
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    if (!conn_id_) {
        std::printf("writeback: no writeback connector for CRTC %u\n", crtc_id);
        return false;
    }
    uint32_t formats_blob = 0;
    prop_crtc_ = prop_id(drm_fd, conn_id_, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID");
    prop_fb_ = prop_id(drm_fd, conn_id_, DRM_MODE_OBJECT_CONNECTOR, "WRITEBACK_FB_ID");
    prop_fence_ = prop_id(drm_fd, conn_id_, DRM_MODE_OBJECT_CONNECTOR, "WRITEBACK_OUT_FENCE_PTR");
    prop_id(drm_fd, conn_id_, DRM_MODE_OBJECT_CONNECTOR, "WRITEBACK_PIXEL_FORMATS", nullptr, &formats_blob);
    nv12_ = false;
    if (formats_blob) {
        drmModePropertyBlobRes* b = drmModeGetPropertyBlob(drm_fd, formats_blob);
        if (b) {
            const uint32_t* f = (const uint32_t*)b->data;
            for (uint32_t i = 0; i < b->length / 4; i++)
                if (f[i] == DRM_FORMAT_NV12) nv12_ = true;
            drmModeFreePropertyBlob(b);
        }
    }
    if (!prop_crtc_ || !prop_fb_ || !prop_fence_ || !nv12_) {
        std::printf("writeback: connector %u unusable (crtc %u fb %u fence %u nv12 %d)\n", conn_id_, prop_crtc_,
                    prop_fb_, prop_fence_, nv12_);
        conn_id_ = 0;
        return false;
    }
    std::printf("writeback: connector %u on CRTC %u, NV12\n", conn_id_, crtc_id);
    return true;
}

bool Writeback::connect(bool on) {
    for (int tries = 0; tries < 40; tries++) {
        drmModeAtomicReq* req = drmModeAtomicAlloc();
        if (!req) return false;
        drmModeAtomicAddProperty(req, conn_id_, prop_crtc_, on ? crtc_ : 0);
        // Only the writeback connector changes: the VOP takes it without a
        // modeset (vop2_wb_connector_changed_only), but the core wants leave.
        const int r = drmModeAtomicCommit(drm_, req, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
        drmModeAtomicFree(req);
        if (!r) return true;
        if (r != -EBUSY) {
            std::fprintf(stderr, "writeback: connector %s refused: %s\n", on ? "on" : "off", std::strerror(-r));
            return false;
        }
        usleep(5000);                           // a flip in flight
    }
    std::fprintf(stderr, "writeback: connector %s: the display stayed busy\n", on ? "on" : "off");
    return false;
}

bool Writeback::start(int w, int h, int buffers) {
    if (!available() || running_) return running_;
    w_ = w;
    h_ = h;
    vs_ = (h + 15) & ~15;
    bufs_.assign((size_t)buffers, Buf{});
    for (Buf& b : bufs_) {
        drm_mode_create_dumb c{};
        c.width = (uint32_t)w;
        c.height = (uint32_t)(vs_ * 3 / 2);
        c.bpp = 8;
        if (drmIoctl(drm_, DRM_IOCTL_MODE_CREATE_DUMB, &c)) {
            std::fprintf(stderr, "writeback: buffer: %s\n", std::strerror(errno));
            free_buffers();
            return false;
        }
        b.handle = c.handle;
        b.stride = c.pitch;
        b.size = c.size;
        const uint32_t handles[4] = {c.handle, c.handle, 0, 0};
        const uint32_t pitches[4] = {c.pitch, c.pitch, 0, 0};
        const uint32_t offsets[4] = {0, c.pitch * (uint32_t)vs_, 0, 0};
        if (drmModeAddFB2(drm_, (uint32_t)w, (uint32_t)h, DRM_FORMAT_NV12, handles, pitches, offsets, &b.fb, 0) ||
            drmPrimeHandleToFD(drm_, c.handle, DRM_CLOEXEC | DRM_RDWR, &b.fd)) {
            std::fprintf(stderr, "writeback: framebuffer: %s\n", std::strerror(errno));
            free_buffers();
            return false;
        }
    }
    {
        std::lock_guard<std::mutex> lk(m_);
        ring_ = WbRing(buffers);
    }
    if (!connect(true)) {
        free_buffers();
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(m_);
        running_ = true;
        captures_ = misses_ = 0;
    }
    std::printf("writeback: capturing %dx%d NV12 (stride %u, %d buffers)\n", w, h, bufs_[0].stride, buffers);
    return true;
}

void Writeback::stop() {
    if (!running_ && bufs_.empty()) return;
    {
        std::unique_lock<std::mutex> lk(m_);
        running_ = false;
        ring_.armed = false;
        // a commit under way, or a picture being written: its buffer is the VOP's
        cv_.wait_for(lk, std::chrono::milliseconds(200),
                     [this] { return !ring_.any(WbRing::Attached) && !ring_.any(WbRing::Writing); });
        for (WbRing::Slot& s : ring_.slots)
            if (s.fence >= 0) { close(s.fence); s.fence = -1; }
    }
    if (conn_id_) connect(false);
    std::printf("writeback: stopped (%llu pictures, %llu commits with no buffer free)\n",
                (unsigned long long)captures_, (unsigned long long)misses_);
    free_buffers();
}

void Writeback::free_buffers() {
    for (Buf& b : bufs_) {
        if (b.fd >= 0) close(b.fd);
        if (b.fb) drmModeRmFB(drm_, b.fb);
        if (b.handle) {
            drm_mode_destroy_dumb d{};
            d.handle = b.handle;
            drmIoctl(drm_, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
        }
    }
    bufs_.clear();
}

void Writeback::attach(_drmModeAtomicReq* req) {
    std::lock_guard<std::mutex> lk(m_);
    if (!running_) return;
    const int i = ring_.attach();
    if (i < 0) {
        misses_++;
        return;
    }
    drmModeAtomicAddProperty(req, conn_id_, prop_crtc_, crtc_);
    drmModeAtomicAddProperty(req, conn_id_, prop_fb_, bufs_[(size_t)i].fb);
    drmModeAtomicAddProperty(req, conn_id_, prop_fence_, (uint64_t)(uintptr_t)&ring_.slots[(size_t)i].fence);
}

void Writeback::committed(bool ok) {
    {
        std::lock_guard<std::mutex> lk(m_);
        if (ring_.attached < 0) return;
        ring_.committed(ok);
        if (ok) captures_++;
    }
    cv_.notify_all();
}

void Writeback::arm() {
    std::lock_guard<std::mutex> lk(m_);
    if (running_) ring_.arm();
}

bool Writeback::take(Picture& p, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::unique_lock<std::mutex> lk(m_);
    for (;;) {
        // the fences of the pictures being written
        pollfd fds[8];
        int idx[8], n = 0;
        for (size_t i = 0; i < ring_.slots.size() && n < 8; i++) {
            WbRing::Slot& s = ring_.slots[i];
            if (s.st != WbRing::Writing) continue;
            if (s.fence < 0) { ring_.written((int)i); continue; }   // no fence: taken as written
            fds[n] = {s.fence, POLLIN, 0};
            idx[n++] = (int)i;
        }
        if (n) {
            const int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            lk.unlock();
            const int r = poll(fds, (nfds_t)n, ring_.any(WbRing::Ready) ? 0 : std::max(0, std::min(left, 50)));
            lk.lock();
            for (int k = 0; r > 0 && k < n; k++) {
                if (!(fds[k].revents & (POLLIN | POLLERR | POLLNVAL))) continue;
                WbRing::Slot& s = ring_.slots[(size_t)idx[k]];
                if (s.fence == fds[k].fd) { close(s.fence); s.fence = -1; }
                ring_.written(idx[k]);
            }
        }
        const int i = ring_.take();
        if (i >= 0) {
            const Buf& b = bufs_[(size_t)i];
            p.index = i;
            p.fd = b.fd;
            p.w = w_;
            p.h = h_;
            p.stride = (int)b.stride;
            p.ver_stride = vs_;
            p.size = b.size;
            p.seq = ring_.slots[(size_t)i].seq;
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline || !running_) return false;
        if (!n) cv_.wait_until(lk, deadline);   // no commit has captured yet
    }
}

void Writeback::release(const Picture& p) {
    {
        std::lock_guard<std::mutex> lk(m_);
        ring_.release(p.index);
    }
    cv_.notify_all();
}

}  // namespace display
