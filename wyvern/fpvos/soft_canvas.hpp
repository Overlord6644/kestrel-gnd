#pragma once
// render::Canvas on a plain picture, for what the instruments use of it:
// coloured triangles and words. The rest of the interface does nothing.
#include "render/canvas.hpp"
#include "ui_lvgl/font_atlas.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class SoftCanvas final : public render::Canvas {
public:
    SoftCanvas(int w, int h, std::string fonts);
    const std::vector<uint32_t>& pixels() const { return pixels_; }   // premultiplied ARGB
    // Rows changed since the last clear_frame, top first; y0 > y1: none.
    void clear_frame();
    int y0() const { return y0_; }
    int y1() const { return y1_; }

    void set_fade(float alpha) override { fade_ = alpha; }
    void triangles(const float* v, int n, const float* mvp, bool strip = false) override;
    float text_width(const char* text, float scale) override;
    void text(const char* text, float x, float y, float scale, bool right_align = false,
              float r = 1.0f, float g = 1.0f, float b = 1.0f) override;

    void bind_thread() override {}
    void init() override {}
    void cache_text(const char*) override {}
    void begin_frame(int, int) override {}
    void viewport(int, int) override {}
    void clip(int, int, int, int) override {}
    void unclip() override {}
    void clear() override {}
    void blend_over() override {}
    void set_transform(const float*) override {}
    render::ImageId make_image(int w, int h, const void* pixels, bool = false) override;
    void update_image(render::ImageId id, int w, int h, const void* pixels) override;
    void free_image(render::ImageId id) override { images_.erase(id); }
    bool video_supported() const override { return false; }
    render::ImageId make_video() override { return 0; }
    bool import_video(render::ImageId, const render::VideoFrame&, unsigned* = nullptr) override { return false; }
    void video_quad(render::ImageId, const float*, const float*, float) override {}
    void image_warp_quad(render::ImageId, const float*, const float*, float) override {}
    bool snapshot(render::ImageId&, int, int) override { return false; }
    bool begin_layer(render::ImageId&, int, int) override { return false; }
    void end_layer(int, int) override {}
    void copy_quad(render::ImageId, const float*, const float*, float) override {}
    void solid_quad(const float*, float, float, float, float) override {}
    float text_quad(const char*, float, float, float, int, const float*, float) override { return 0; }
    void panel(float, float, float, float, float, float, float, float) override {}
    void trapezoid(float, float, float, float, float, float, float, float, float, float) override {}
    void poly(const std::vector<math::Vec2>&, float, float, float, float) override {}
    void hex_panel(float, float, float, float, float, float, float, float, bool, int, int, float, float, bool) override {}
    void arc(float, float, float, float, float, float, float, float, float, float) override {}
    void grid_arc(float, float, float, float, float, float, float) override {}
    void glow_line(const std::vector<math::Vec2>&, float, float, float, float, float) override {}
    void icon(render::ImageId, float, float, float, float, float, float, float, float) override {}
    void icon_quad(render::ImageId, math::Vec2, math::Vec2, math::Vec2, math::Vec2, float, float, float) override {}
    // A picture (B G R A, premultiplied) over a quad given as a strip, x y z u v each.
    void image_quad(render::ImageId image, const float* v, float r, float g, float b, float alpha) override;
    void text_wipe(const char*, float, float, float, bool, float, float, float, float, float) override {}
    void stacked_bar(float, float, float, float, float, bool, float, float, float, float, float, float, float, float,
                     float, float, float, float, float, float, float, float, float, float, float, float,
                     float, float, float, float) override {}
    void signal_bar(float, float, float, float, float, float, float) override {}
    void seg_track(float, float, float, float, int, float, bool, float, float, float, float, float, float) override {}
    void fade_wedge(const float*, const float*, const float*, const float*, int, float, float, float) override {}
    void fade_rule(float, float, float, float, float, float, float, float, float, float) override {}
    void rail_glow(float, float, float, float, float, float, float) override {}
    void set_feather(float) override {}

private:
    int w_, h_, y0_, y1_;
    float fade_ = 1;
    std::string fonts_;
    std::vector<uint32_t> pixels_;
    struct Image { int w = 0, h = 0; std::vector<uint32_t> px; };
    std::map<render::ImageId, Image> images_;
    render::ImageId next_image_ = 1;
    std::map<int, std::unique_ptr<kestrel_ui::FontAtlas>> atlases_;      // by size in pixels
    std::map<std::pair<int, std::string>, canopy::AlphaSurface> words_;
    // Frustum units to pixels: x right and y up from the centre, 1 = half the height.
    float px(float x) const { return (float)w_ / 2 + x * (float)h_ / 2; }
    float py(float y) const { return (float)h_ / 2 - y * (float)h_ / 2; }
    const kestrel_ui::FontAtlas& atlas(float scale, int& size);
    void over(int x, int y, float r, float g, float b, float a);
};
