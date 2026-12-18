// The recording's HUD overlay track (ui/overlay_track.hpp) from the VRX Pro's
// HUD: hud/osd_overlay.hpp says how, and which layers.
#include "hud/osd_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "hud/osd_detail.hpp"
#include "ui/overlay_track.hpp"

HudOverlay* hud_overlay_new() { return new HudOverlay(); }
void HudOverlayFree::operator()(HudOverlay* o) const { delete o; }

bool HudOverlay::Clock::operator==(const Clock& o) const {
    return drawn == o.drawn && !strcmp(text, o.text) && x == o.x && y == o.y && icon == o.icon && gap == o.gap &&
           scale == o.scale;
}

HudOverlay::HudOverlay() {
    // id, z, group, region, alpha mask
    layers_ = {
        {11, 1, kClock, 0, false},
        {0, 2, kCanopy, 1, false},
        {1, 3, kCanopy, 2, false},
        {10, 4, kBf, 0, false},
        {8, 5, kEdge, 1, true},
        {9, 6, kEdge, 2, true},
    };
}
// Its textures go with the GL context (they are let go on the HUD's thread
// when the recording ends: release()).
HudOverlay::~HudOverlay() = default;

uint64_t HudOverlay::take_us(OSD& osd) {
    HudOverlay& o = *osd.overlay_;
    std::lock_guard<std::mutex> l(o.mutex_);
    const uint64_t us = o.us_;
    o.us_ = 0;
    return us;
}

void HudOverlay::release(render::Canvas& canvas) {
    for (Texture& t : groups_) {
        for (render::ImageId& i : t.tex)
            if (i) { canvas.free_image(i); i = 0; }
        t = Texture();
    }
}

HudOverlay::Rect HudOverlay::region(const Layer& l) const {
    // The wings either side of the middle; the rails above and below it.
    if (l.region == 0) return {0, 0, w_, h_};
    if (l.group == kEdge) return l.region == 1 ? Rect{0, 0, w_, h_ / 2} : Rect{0, h_ / 2, w_, h_ - h_ / 2};
    return l.region == 1 ? Rect{0, 0, w_ / 2, h_} : Rect{w_ / 2, 0, w_ - w_ / 2, h_};
}

HudOverlay::Rect HudOverlay::tiles_bbox(const Texture& t, const Rect& r, uint8_t bits) const {
    const int T = render::Canvas::kLayerTile;
    const int tw = (w_ + T - 1) / T, th = (h_ + T - 1) / T;
    if (t.tiles.size() != (size_t)tw * th) return {};
    // The tiles that touch r; what they cover, cut to r.
    const int c0 = r.x / T, c1 = (r.x + r.w - 1) / T, r0 = r.y / T, r1 = (r.y + r.h - 1) / T;
    int x0 = INT32_MAX, y0 = INT32_MAX, x1 = -1, y1 = -1;
    for (int y = r0; y <= r1; y++)
        for (int x = c0; x <= c1; x++)
            if (t.tiles[(size_t)y * tw + x] & bits) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    if (x1 < 0) return {};
    const int px0 = std::max(r.x, x0 * T), py0 = std::max(r.y, y0 * T);
    const int px1 = std::min(r.x + r.w, (x1 + 1) * T), py1 = std::min(r.y + r.h, (y1 + 1) * T);
    return {px0, py0, px1 - px0, py1 - py0};
}

// r (screen pixels, inside the layer's rect) read back and given, in the
// layer's own coordinates: straight alpha, as the track has it.
void HudOverlay::give(render::Canvas& canvas, overlay::Encoder& enc, Layer& l, const Rect& r) {
    if (r.empty()) return;
    const Texture& t = groups_[l.group];
    const size_t n = (size_t)r.w * r.h;
    rgba_.resize(n * 4);
    if (!canvas.read_layer(t.tex[t.cur], r.x, r.y, r.w, r.h, rgba_.data())) return;
    const int lx = r.x - l.rect.x, ly = r.y - l.rect.y;
    if (l.alpha) {
        // Drawn white: its alpha is all there is.
        alpha_.resize(n);
        for (size_t i = 0; i < n; i++) alpha_[i] = rgba_[i * 4 + 3];
        enc.image_alpha(l.id, lx, ly, r.w, r.h, alpha_.data(), (size_t)r.w);
        return;
    }
    std::vector<uint32_t> px(n);
    for (size_t i = 0; i < n; i++) {
        const uint8_t* p = &rgba_[i * 4];
        const unsigned a = p[3];
        if (!a) { px[i] = 0; continue; }
        auto un = [a](unsigned c) { return std::min(255u, (c * 255u + a / 2) / a); };
        px[i] = (uint32_t)a << 24 | un(p[0]) << 16 | un(p[1]) << 8 | un(p[2]);
    }
    enc.image(l.id, lx, ly, r.w, r.h, std::move(px));
}

void OSD::set_overlay(overlay::Encoder* encoder) {
    {
        std::lock_guard<std::mutex> l(overlay_->mutex_);
        overlay_->encoder_ = encoder;
        overlay_->fresh_ = true;
    }
    signal_render(prof::kWakeOther);
}

namespace {
// A point of a layer's plane (z 0 in its model space) on the screen, in
// pixels from the top left, through model then vp (math_utils' row vectors).
bool project(const float* model, const float* vp, float x, float y, int w, int h, float& sx, float& sy) {
    float world[4], clip[4];
    const float p[4] = {x, y, 0.0f, 1.0f};
    for (int j = 0; j < 4; j++) world[j] = p[0] * model[j] + p[1] * model[4 + j] + p[2] * model[8 + j] + p[3] * model[12 + j];
    for (int j = 0; j < 4; j++) clip[j] = world[0] * vp[j] + world[1] * vp[4 + j] + world[2] * vp[8 + j] + world[3] * vp[12 + j];
    if (clip[3] <= 1e-6f) return false;
    sx = (clip[0] / clip[3] * 0.5f + 0.5f) * w;
    sy = (0.5f - clip[1] / clip[3] * 0.5f) * h;
    return true;
}
// Where the Dynamic HUD has moved a layer, as one offset: the point of its
// plane drawn at (cx, cy) at rest, drawn with the motion. A wing is yawed, so
// its far end moves a little less than its near one, and the bank is a
// rotation: neither is an offset, and the track's reader draws the layer
// shifted whole, by its middle's motion.
void layer_motion(const float* rest, const float* live, const float* vp, float fw, float fh, int w, int h,
            float cx, float cy, int& dx, int& dy) {
    float best = 1e30f, bu = 0, bv = 0, span_u = 1.5f * fw, span_v = 1.5f * fh;
    for (int pass = 0; pass < 3; pass++) {
        const float u0 = bu, v0 = bv;
        for (int j = -8; j <= 8; j++)
            for (int i = -8; i <= 8; i++) {
                const float u = u0 + span_u * i / 8.0f, v = v0 + span_v * j / 8.0f;
                float sx, sy;
                if (!project(rest, vp, u, v, w, h, sx, sy)) continue;
                const float d = (sx - cx) * (sx - cx) + (sy - cy) * (sy - cy);
                if (d < best) { best = d; bu = u; bv = v; }
            }
        span_u /= 8.0f; span_v /= 8.0f;
    }
    float rx, ry, lx, ly;
    if (!project(rest, vp, bu, bv, w, h, rx, ry) || !project(live, vp, bu, bv, w, h, lx, ly)) { dx = dy = 0; return; }
    dx = (int)lroundf(lx - rx);
    dy = (int)lroundf(ly - ry);
}
uint8_t unit(float v) { return (uint8_t)std::clamp((int)lroundf(v * 255.0f), 0, 255); }
}  // namespace

void OSD::capture_overlay(Frame& f) {
    HudOverlay& o = *overlay_;
    std::lock_guard<std::mutex> lock(o.mutex_);
    const HudOverlay::Clock clock = o.clock;
    const HudOverlay::Edge edge = o.edge;
    o.clock.drawn = false;
    o.edge.drawn = false;
    if (!o.encoder_) {
        if (o.groups_[0].tex[0] || o.groups_[1].tex[0] || o.groups_[2].tex[0] || o.groups_[3].tex[0]) o.release(*canvas_);
        return;
    }
    overlay::Encoder& enc = *o.encoder_;
    if (!enc.started()) return;
    const uint64_t t0 = get_time_us();
    const int W = f.screen_w, H = f.screen_h;
    if (W != o.w_ || H != o.h_ || o.fresh_) {
        if (W != o.w_ || H != o.h_) o.release(*canvas_);
        o.w_ = W; o.h_ = H;
        for (auto& l : o.layers_) l.known = false;
        o.fresh_ = false;
    }
    const bool sync = enc.begin(t0);

    // ---- each group drawn at rest, into its texture -------------------------------
    int px = 0, py = 0, pw = W, ph = H;
    if (dev) dev->picture_rect(W, H, px, py, pw, ph);
    auto begin = [&](HudOverlay::Texture& t) {
        t.cur ^= 1;
        canvas_->unclip();   // cleared whole: outside the picture too
        const bool ok = canvas_->begin_layer(t.tex[t.cur], W, H);
        canvas_->clip(px, py, pw, ph);
        canvas_->blend_over();
        if (!ok) canvas_->end_layer(W, H);
        return ok;
    };
    auto end = [&](HudOverlay::Texture& t) {
        canvas_->end_layer(W, H);
        if (!canvas_->layer_tiles(t.tex[t.cur], t.have_before ? t.tex[t.cur ^ 1] : 0, W, H, t.tiles)) t.tiles.clear();
        t.have_before = true;
        t.drawn = true;
    };
    for (auto& t : o.groups_) t.drawn = false;
    // The Dynamic HUD's motion taken out: the wings with their yaw and their
    // lift (frame_wings), no bank or shift; the centre's matrix for the rest.
    math::Mat4 rest_l, rest_r, ident;
    math::rotateY(rest_l, 0.26f);
    math::rotateY(rest_r, -0.26f);
    math::rotateY(ident, 0.0f);
    rest_l[13] = ui_lift_[0] * canopy::kLiftHalfHeights * f.frustum_h - std::max(ui_open_[0], ui_band_) * 0.9f * f.frustum_h;
    rest_r[13] = ui_lift_[1] * canopy::kLiftHalfHeights * f.frustum_h - std::max(ui_open_[1], ui_band_) * 0.9f * f.frustum_h;
    const bool canopy_shown = f.canopy_on;
    const bool bf_shown = prefs_.bf_osd && !f.is_menu_open;
    {
        HudOverlay::Texture& t = o.groups_[HudOverlay::kCanopy];
        if (canopy_shown && begin(t)) {
            CanopyIn in = f.canopy;
            in.model_l = rest_l;
            in.model_r = rest_r;
            draw_canopy_hud(in);
            end(t);
        }
    }
    {
        HudOverlay::Texture& t = o.groups_[HudOverlay::kBf];
        if (bf_shown && begin(t)) {
            math::Mat4 keep;
            memcpy(keep, f.mvp_hud_c, sizeof(keep));
            memcpy(f.mvp_hud_c, f.mvp_c, sizeof(keep));
            draw_betaflight(f);
            memcpy(f.mvp_hud_c, keep, sizeof(keep));
            end(t);
        }
    }
    {
        // The rails: a white mask at full strength, drawn again only when
        // their shape changes (the fade, the pulse and the colour are the
        // layer's opacity and tint).
        HudOverlay::Texture& t = o.groups_[HudOverlay::kEdge];
        const bool same = t.have_before && t.edge_key.fw == edge.fw && t.edge_key.fh == edge.fh &&
                          t.edge_key.depth == edge.depth && t.edge_key.strength == edge.strength;
        if (edge.drawn && !same && begin(t)) {
            canvas_->set_transform(f.mvp_c);
            canvas_->rail_glow(edge.fw, edge.fh, edge.depth, edge.strength, 1.0f, 1.0f, 1.0f);
            end(t);
            t.edge_key = edge;
        } else if (edge.drawn) {
            for (auto& b : t.tiles) b = 0;   // nothing changed in it, nothing to say where
            t.drawn = true;
        }
    }
    {
        HudOverlay::Texture& t = o.groups_[HudOverlay::kClock];
        if (clock.drawn && !(t.have_before && t.clock_key == clock)) {
            if (begin(t)) {
                canvas_->set_transform(f.mvp_c);
                canvas_->icon(clock_tex, clock.x, clock.y, clock.icon, clock.icon, 1.0f, 1.0f, 1.0f);
                canvas_->text(clock.text, clock.x + clock.icon + clock.gap, clock.y, clock.scale, false, 1.0f, 1.0f, 1.0f);
                end(t);
                t.clock_key = clock;
            }
        } else if (clock.drawn) {
            for (auto& b : t.tiles) b = 0;
            t.drawn = true;
        }
    }
    // ---- each layer: defined, changed, moved, faded --------------------------------
    for (auto& l : o.layers_) {
        HudOverlay::Texture& t = o.groups_[l.group];
        const bool shown = t.drawn;
        const HudOverlay::Rect reg = o.region(l);
        const HudOverlay::Rect used = shown ? o.tiles_bbox(t, reg, 2) : HudOverlay::Rect();
        auto inside = [](const HudOverlay::Rect& a, const HudOverlay::Rect& b) {
            return a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h;
        };
        if (!l.known || sync || (!used.empty() && !inside(used, l.rect))) {
            // Defined again: as big as what it holds (and held, between syncs).
            HudOverlay::Rect r = used;
            if (l.known && !sync && !l.placeholder) {
                if (r.empty()) r = l.rect;
                else {
                    const int x0 = std::min(r.x, l.rect.x), y0 = std::min(r.y, l.rect.y);
                    const int x1 = std::max(r.x + r.w, l.rect.x + l.rect.w), y1 = std::max(r.y + r.h, l.rect.y + l.rect.h);
                    r = {x0, y0, x1 - x0, y1 - y0};
                }
            }
            // Nothing in it yet: a tile's worth where it would be, which what
            // it holds later replaces rather than joins.
            l.placeholder = r.empty() && (!l.known || l.placeholder);
            if (r.empty()) r = l.placeholder ? HudOverlay::Rect{reg.x, reg.y, render::Canvas::kLayerTile, render::Canvas::kLayerTile}
                                             : l.rect;
            l.rect = r;
            enc.define(l.id, l.z, r.x, r.y, r.w, r.h);
            l.known = true;
            l.dx = l.dy = 0;
            l.opa = l.r = l.g = l.b = 255;
            l.visible = true;
            l.pending = true;
        }
        // Its pixels: whole when new or shown again after being defined
        // unseen, else the tiles that changed.
        if (shown) {
            if (l.pending) o.give(*canvas_, enc, l, l.rect);
            else {
                const HudOverlay::Rect c = o.tiles_bbox(t, l.rect, 1);
                o.give(*canvas_, enc, l, c);
            }
            l.pending = false;
        }
        // Where it is drawn, how strongly, whether at all.
        int dx = 0, dy = 0;
        uint8_t opa = 255, r = 255, g = 255, b = 255;
        if (shown && !l.rect.empty()) {
            const float cx = l.rect.x + l.rect.w * 0.5f, cy = l.rect.y + l.rect.h * 0.5f;
            if (l.group == HudOverlay::kCanopy)
                layer_motion(l.region == 1 ? rest_l : rest_r, l.region == 1 ? f.model_l : f.model_r, f.tmp, f.frustum_w,
                       f.frustum_h, W, H, cx, cy, dx, dy);
            else if (l.group == HudOverlay::kBf)
                layer_motion(ident, f.model_hud_c, f.tmp, f.frustum_w, f.frustum_h, W, H, cx, cy, dx, dy);
            else if (l.group == HudOverlay::kClock)
                layer_motion(ident, f.model_top, f.tmp, f.frustum_w, f.frustum_h, W, H, cx, cy, dx, dy);
            else {
                opa = unit(edge.a);
                r = unit(edge.r); g = unit(edge.g); b = unit(edge.b);
            }
        }
        if (shown && (dx != l.dx || dy != l.dy)) {
            enc.offset(l.id, dx, dy);
            l.dx = dx; l.dy = dy;
        }
        if (shown && (opa != l.opa || r != l.r || g != l.g || b != l.b)) {
            enc.opacity(l.id, opa, r, g, b);
            l.opa = opa; l.r = r; l.g = g; l.b = b;
        }
        if (shown != l.visible) {
            enc.show(l.id, shown);
            l.visible = shown;
        }
    }
    enc.end();
    o.us_ += get_time_us() - t0;
}
