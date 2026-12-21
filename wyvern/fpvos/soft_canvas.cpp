#include "wyvern/fpvos/soft_canvas.hpp"

#include <algorithm>
#include <cmath>

SoftCanvas::SoftCanvas(int w, int h, std::string fonts)
    : w_(w), h_(h), y0_(h), y1_(-1), fonts_(std::move(fonts)), pixels_((size_t)w * h) {}

void SoftCanvas::clear_frame() {
    if (y0_ <= y1_) std::fill(pixels_.begin() + (ptrdiff_t)y0_ * w_, pixels_.begin() + (ptrdiff_t)(y1_ + 1) * w_, 0u);
    y0_ = h_;
    y1_ = -1;
}

// Premultiplied colour over what is there.
void SoftCanvas::over(int x, int y, float r, float g, float b, float a) {
    uint32_t& p = pixels_[(size_t)y * w_ + x];
    const float k = 1 - a;
    auto mix = [&](float c, int shift) {
        return (uint32_t)std::min(255.0f, c * 255 + (float)((p >> shift) & 255) * k + 0.5f) << shift;
    };
    p = mix(a, 24) | mix(r, 16) | mix(g, 8) | mix(b, 0);
    y0_ = std::min(y0_, y);
    y1_ = std::max(y1_, y);
}

void SoftCanvas::triangles(const float* v, int n, const float*, bool) {
    for (int i = 0; i + 2 < n; i += 3, v += 18) {
        const float ax = px(v[0]), ay = py(v[1]), bx = px(v[6]), by = py(v[7]), cx = px(v[12]), cy = py(v[13]);
        const float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (std::fabs(area) < 1e-4f) continue;
        const int x0 = std::max(0, (int)std::ceil(std::min({ax, bx, cx}) - 0.5f));
        const int x1 = std::min(w_ - 1, (int)std::floor(std::max({ax, bx, cx}) - 0.5f));
        const int y0 = std::max(0, (int)std::ceil(std::min({ay, by, cy}) - 0.5f));
        const int y1 = std::min(h_ - 1, (int)std::floor(std::max({ay, by, cy}) - 0.5f));
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                const float sx = (float)x + 0.5f, sy = (float)y + 0.5f;
                const float wa = ((bx - sx) * (cy - sy) - (by - sy) * (cx - sx)) / area;
                const float wb = ((cx - sx) * (ay - sy) - (cy - sy) * (ax - sx)) / area;
                const float wc = 1 - wa - wb;
                // A pixel on a shared edge belongs to one of the two.
                if (wa < 0 || wb < 0 || wc <= 0) continue;
                const float a = v[5] * wa + v[11] * wb + v[17] * wc;
                if (a < 0.004f) continue;
                over(x, y, v[2] * wa + v[8] * wb + v[14] * wc, v[3] * wa + v[9] * wb + v[15] * wc,
                     v[4] * wa + v[10] * wb + v[16] * wc, a);
            }
    }
}

// The size baked nearest to what the HDMI screen's text cell gives: its 64
// pixel cell holds 40 pixel letters.
const kestrel_ui::FontAtlas& SoftCanvas::atlas(float scale, int& size) {
    size = std::clamp((int)std::lround(scale * (float)h_ / 2 * 40 / 64), 8, 48);
    auto& a = atlases_[size];
    if (!a) a = std::make_unique<kestrel_ui::FontAtlas>(fonts_ + "/font-" + std::to_string(size) + ".kuf");
    return *a;
}

float SoftCanvas::text_width(const char* text, float scale) {
    int size;
    return atlas(scale, size).advance(text) * 2 / (float)h_;
}

void SoftCanvas::text(const char* text, float x, float y, float scale, bool right, float r, float g, float b) {
    if (!text[0]) return;
    int size;
    const kestrel_ui::FontAtlas& font = atlas(scale, size);
    if (words_.size() > 2000) words_.clear();
    auto& s = words_[{size, text}];
    if (!s.width) s = font.rasterize(text);
    const int left = (int)std::lround(px(x) - (right ? font.advance(text) : 0));
    const int top = (int)std::lround(py(y)) - s.height;
    for (int j = std::max(0, -top); j < s.height && top + j < h_; j++)
        for (int i = std::max(0, -left); i < s.width && left + i < w_; i++) {
            const uint8_t ink = s.pixels[(size_t)j * s.width + i];
            if (!ink) continue;
            const float a = (float)ink / 255 * fade_;
            over(left + i, top + j, r * a, g * a, b * a, a);
        }
}

render::ImageId SoftCanvas::make_image(int w, int h, const void* pixels, bool) {
    const render::ImageId id = next_image_++;
    update_image(id, w, h, pixels);
    return id;
}

void SoftCanvas::update_image(render::ImageId id, int w, int h, const void* pixels) {
    Image& im = images_[id];
    im.w = w;
    im.h = h;
    im.px.assign((const uint32_t*)pixels, (const uint32_t*)pixels + (size_t)w * h);
}

void SoftCanvas::image_quad(render::ImageId id, const float* v, float r, float g, float b, float alpha) {
    const auto found = images_.find(id);
    if (found == images_.end() || !found->second.w) return;
    const Image& im = found->second;
    const float a_ = alpha * fade_;
    auto sample = [&](float u, float t, float* out) {          // bilinear, edges held
        const float x = std::clamp(u * (float)im.w - 0.5f, 0.0f, (float)im.w - 1.001f);
        const float y = std::clamp(t * (float)im.h - 0.5f, 0.0f, (float)im.h - 1.001f);
        const int x0 = (int)x, y0 = (int)y;
        const float fx = x - (float)x0, fy = y - (float)y0;
        const uint32_t* p = &im.px[(size_t)y0 * im.w + x0];
        const uint32_t q[4] = {p[0], p[1], p[im.w], p[im.w + 1]};
        const float w4[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        for (int c = 0; c < 4; c++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += (float)((q[k] >> (8 * c)) & 255) * w4[k];
            out[c] = s / 255;                                  // b g r a
        }
    };
    static const int order[2][3] = {{0, 1, 2}, {1, 3, 2}};
    for (const auto& t : order) {
        const float* A = v + 5 * t[0]; const float* B = v + 5 * t[1]; const float* C = v + 5 * t[2];
        const float ax = px(A[0]), ay = py(A[1]), bx = px(B[0]), by = py(B[1]), cx = px(C[0]), cy = py(C[1]);
        const float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (std::fabs(area) < 1e-4f) continue;
        const int x0 = std::max(0, (int)std::ceil(std::min({ax, bx, cx}) - 0.5f));
        const int x1 = std::min(w_ - 1, (int)std::floor(std::max({ax, bx, cx}) - 0.5f));
        const int y0 = std::max(0, (int)std::ceil(std::min({ay, by, cy}) - 0.5f));
        const int y1 = std::min(h_ - 1, (int)std::floor(std::max({ay, by, cy}) - 0.5f));
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                const float sx = (float)x + 0.5f, sy = (float)y + 0.5f;
                const float wa = ((bx - sx) * (cy - sy) - (by - sy) * (cx - sx)) / area;
                const float wb = ((cx - sx) * (ay - sy) - (cy - sy) * (ax - sx)) / area;
                const float wc = 1 - wa - wb;
                if (wa < 0 || wb < 0 || wc <= 0) continue;
                float c[4];
                sample(A[3] * wa + B[3] * wb + C[3] * wc, A[4] * wa + B[4] * wb + C[4] * wc, c);
                const float a = c[3] * a_;
                if (a < 0.004f) continue;
                over(x, y, c[2] * r * a_, c[1] * g * a_, c[0] * b * a_, a);
            }
    }
}
