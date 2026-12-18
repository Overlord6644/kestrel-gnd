#pragma once
#include "lvgl.h"
#include <array>
#include <string>
#include <vector>
namespace kestrel_ui {
// Betaflight's cells baked at this screen's size (tools/ui_bf_bake.cpp, KBF2),
// laid out as the VRX Pro lays them: the 53 x 20 canvas over the whole screen,
// each run of cells from its column, a letter as wide as itself.
class BetaflightAtlas {
public:
    explicit BetaflightAtlas(const std::string& path);
    bool available() const {return !pixels_.empty();}
    // A glyph as the VRX Pro draws it, in one image: a soft shadow 1.5 px
    // down and right at 55%, then the glyph in the theme's text colour at 92%,
    // at a screen height px high. Baked by LVGL at first use; a new colour or
    // height bakes them again.
    struct Baked {std::vector<uint32_t> pixels;int w=0,h=0;};
    const Baked& baked(unsigned glyph,lv_color_t text,int height);
    // The pen's move after a glyph at scale (screen height over the atlas').
    double advance(unsigned glyph,double scale) const {return advance_q8_[glyph]/256.0*scale;}
    int width(unsigned glyph) const {return int(glyphs_[glyph].header.w);}
    int glyph_height() const {return glyph_height_;}
    // The shadow's offset at this screen's height, pixels.
    static int shadow_px(int height) {return (3*height+1080)/2160;}
private:
    int glyph_width_=36, glyph_height_=54;
    std::vector<uint32_t> pixels_;
    std::array<lv_image_dsc_t,512> glyphs_{};
    std::array<int,512> advance_q8_{};
    std::array<Baked,512> baked_;
    lv_color_t baked_text_{};
    int baked_height_=0;
};
// The OSD on screen: each canvas row drawn once per change into its own band
// (as wide as the row's glyphs reach, as tall as a glyph and its shadow), from
// which the screen is painted; a change redraws only the cells it moves - the
// cell and the rest of its run - and repaints only them on screen.
class BetaflightOsd {
public:
    using Grid=std::array<uint16_t,1060>;
    BetaflightOsd(const std::string& atlas,int width,int height);
    bool available() const {return atlas_.available();}
    bool visible() const {return visible_;}
    // Shows grid in the text colour (nothing when not visible), invalidating
    // on object the areas that change.
    void update(lv_obj_t* object,const Grid& grid,bool visible,lv_color_t text);
    void draw(lv_layer_t* layer) const;
    // For the HUD overlay track (view_overlay.cpp): the cells shown (none
    // while not visible), and the screen rows a canvas row's band covers.
    const Grid& grid() const {return grid_;}
    void row_span(int row,int& y1,int& y2) const {y1=top(row);y2=top(row)+band_height()-1;}
private:
    // Where a row's cells go: x of each, and its last column with the shadow
    // (x2 < x: nothing drawn).
    struct Place {int x=0,x2=-1;};
    using Row=std::array<Place,53>;
    struct Band {
        std::vector<uint32_t> pixels;
        lv_image_dsc_t image{};
        int x1=0,x2=-1;                  // the columns it holds
        std::vector<lv_area_t> spans;    // its glyphs' extents, merged, x only
    };
    Row place(const Grid& grid,int row) const;
    int top(int row) const {return row*height_/20;}
    int band_height() const {return atlas_.glyph_height()+BetaflightAtlas::shadow_px(height_);}
    // Clears columns x1..x2 of a row's band and draws its glyphs there again.
    void paint(int row,const Grid& grid,const Row& at,int x1,int x2);
    void invalidate(lv_obj_t* object,int row,int x1,int x2) const;
    BetaflightAtlas atlas_;
    int width_,height_;
    Grid grid_{};
    std::array<Band,20> bands_;
    lv_color_t text_{};
    bool visible_=false;
};
}
