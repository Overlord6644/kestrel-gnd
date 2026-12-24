#include "wyvern/instruments/instruments.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace instruments {
namespace {

// Positions are those of a 1920x1080 screen, from its centre, y down.
constexpr float kPxPerDeg = 8.0f;          // the ladder; today's OSD has the same
constexpr float kTapeX = 690.0f, kTapeHalf = 150.0f;
constexpr float kUnderTape = 176.0f;       // load, climb
constexpr float kRad = 0.01745329f;

struct P { float x, y; };

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// Lines and shapes of one frame, sent to the GPU in one go; the words after.
class Pen {
public:
    Pen(render::Canvas& c, const Look& l) : c_(c), l_(l), k_(l.frustum_h / 540.0f) {}

    // A line with a soft dark edge, readable over sky as over trees.
    void line(P a, P b, float width, const float* rgb, float alpha_a, float alpha_b) {
        shade_.push_back({a, b, width, rgb, alpha_a, alpha_b});
    }
    void line(P a, P b, float width, const float* rgb, float alpha = 1.0f) { line(a, b, width, rgb, alpha, alpha); }
    void triangle(P a, P b, P c, const float* rgb, float alpha) {
        tri(a, b, c, rgb, alpha, alpha, alpha);
    }
    // size: the letters' height in px; align -1 left, 0 centred, 1 right of x;
    // y: their middle.
    void text(const char* s, float x, float y, float size, int align, const float* rgb, float alpha = 1.0f) {
        words_.push_back({s, x, y, size, align, rgb, alpha});
    }
    // A text's width in plane px at that size.
    float width(const char* s, float size) const { return c_.text_width(s, size * 1.35f * k_) / k_; }
    // A reading as every reading of the HUD is written (ui/canopy_slots.hpp):
    // the value, then its unit against it, a step smaller and quiet whatever
    // colour the value has; both on the value's baseline. align as text().
    void reading(const char* value, const char* unit, float x, float y, float size, int align, const float* rgb,
                 float alpha = 1.0f) {
        const float us = size * kUnitScale, wv = width(value, size), wu = width(unit, us);
        const float left = align < 0 ? x : align > 0 ? x - wv - wu : x - (wv + wu) * 0.5f;
        text(value, left, y, size, -1, rgb, alpha);
        text(unit, left + wv, y + (size - us) * 0.5f, us, -1, l_.text, alpha * kQuiet);
    }
    static constexpr float kUnitScale = 0.72f, kQuiet = 0.6f;
    void flush() {
        std::vector<float> over;
        over.swap(v_);
        for (const Line& s : shade_) quads(s, true);
        for (const Line& s : shade_) quads(s, false);
        v_.insert(v_.end(), over.begin(), over.end());
        if (!v_.empty()) c_.triangles(v_.data(), (int)(v_.size() / 6), l_.mvp);
        c_.set_transform(l_.mvp);
        for (const Word& w : words_) {
            const float scale = w.size * 1.35f * k_;          // the font's line holds more than its capitals
            const float width = c_.text_width(w.s.c_str(), scale);
            const float x = w.x * k_ - (w.align == 0 ? width * 0.5f : w.align > 0 ? width : 0.0f);
            // A dark copy behind it: white figures over a white sky.
            c_.set_fade(w.alpha * l_.fade * 0.6f);
            c_.text(w.s.c_str(), x + 1.6f * k_, -(w.y + 1.6f) * k_ - scale * 0.5f, scale, false, 0, 0, 0);
            c_.set_fade(w.alpha * l_.fade);
            c_.text(w.s.c_str(), x, -w.y * k_ - scale * 0.5f, scale, false, w.rgb[0], w.rgb[1], w.rgb[2]);
        }
        c_.set_fade(1.0f);
    }

private:
    struct Line { P a, b; float width; const float* rgb; float alpha_a, alpha_b; };
    struct Word { std::string s; float x, y, size; int align; const float* rgb; float alpha; };
    render::Canvas& c_;
    const Look& l_;
    const float k_;
    std::vector<float> v_;
    std::vector<Line> shade_;
    std::vector<Word> words_;

    void vertex(P p, const float* rgb, float a) {
        a *= l_.fade;
        v_.insert(v_.end(), {p.x * k_, -p.y * k_, rgb[0] * a, rgb[1] * a, rgb[2] * a, a});
    }
    void tri(P a, P b, P c, const float* rgb, float aa, float ab, float ac) {
        vertex(a, rgb, aa); vertex(b, rgb, ab); vertex(c, rgb, ac);
    }
    void quads(const Line& s, bool shade) {
        static const float black[3] = {0, 0, 0};
        const float dx = s.b.x - s.a.x, dy = s.b.y - s.a.y, len = std::hypot(dx, dy);
        if (len < 0.01f) return;
        const float nx = -dy / len, ny = dx / len;
        const float* rgb = shade ? black : s.rgb;
        const float strength = shade ? 0.5f : 1.0f;
        const float core = shade ? s.width * 0.5f : std::max(0.0f, s.width * 0.5f - 0.5f);
        const float edge = shade ? s.width * 0.5f + 3.5f : s.width * 0.5f + 0.7f;
        const float aa = s.alpha_a * strength, ab = s.alpha_b * strength;
        auto at = [&](const P& p, float o) { return P{p.x + nx * o, p.y + ny * o}; };
        auto quad = [&](float o0, float m0, float o1, float m1) {
            tri(at(s.a, o0), at(s.b, o0), at(s.a, o1), rgb, aa * m0, ab * m0, aa * m1);
            tri(at(s.b, o0), at(s.b, o1), at(s.a, o1), rgb, ab * m0, ab * m1, aa * m1);
        };
        quad(-edge, 0, -core, 1);
        if (core > 0) quad(-core, 1, core, 1);
        quad(core, 1, edge, 0);
    }
};

// The pitch ladder, kept light and short, and clear of the map: what would
// fall on the ring (below kLadderFloor on screen) fades out, whatever the roll.
constexpr float kLadderFloor = 200.0f;
void attitude(Pen& pen, const craft_view& v, const Look& l, bool ring_below) {
    const float c = std::cos(v.roll * kRad), s = std::sin(v.roll * kRad);
    // Rolled right, the world turns left.
    auto world = [&](float x, float y) { return P{x * c + y * s, -x * s + y * c}; };
    auto keep = [&](const P& q) { return ring_below ? clamp01((kLadderFloor - q.y) / 50.0f) : 1.0f; };
    auto line = [&](P a, P b, float w, float alpha_a, float alpha_b) {
        const float ka = keep(a), kb = keep(b);
        if (ka > 0 || kb > 0) pen.line(a, b, w, l.text, alpha_a * ka, alpha_b * kb);
    };

    // The craft: a small fixed mark.
    pen.line({-34, 0}, {-14, 0}, 3, l.accent);
    pen.line({14, 0}, {34, 0}, 3, l.accent);
    pen.line({0, -3}, {0, 3}, 3, l.accent);

    for (int deg = -90; deg <= 90; deg += 10) {
        const float y = (v.pitch - (float)deg) * kPxPerDeg;
        const float a = clamp01((190.0f - std::fabs(y)) / 70.0f) * (deg ? 0.6f : 0.85f);
        if (a <= 0) continue;
        if (!deg) {
            line(world(-70, y), world(-250, y), 2.6f, a, 0);
            line(world(70, y), world(250, y), 2.6f, a, 0);
            continue;
        }
        const float tip = deg > 0 ? 10.0f : -10.0f;    // the ends point at the horizon
        for (float side : {-1.0f, 1.0f}) {
            if (deg > 0)
                line(world(side * 90, y), world(side * 150, y), 2.0f, a * 0.5f, a);
            else                                       // below: dashed
                for (int i = 0; i < 3; i++)
                    line(world(side * (90 + 22 * i), y), world(side * (104 + 22 * i), y), 2.0f, a * (0.5f + 0.25f * i), a * (0.5f + 0.25f * i));
            line(world(side * 150, y), world(side * 150, y + tip), 2.0f, a, a);
            char t[8];
            snprintf(t, sizeof(t), "%d", std::abs(deg));
            const P q = world(side * 174, y);
            if (keep(q) > 0) pen.text(t, q.x, q.y, 17, 0, l.text, a * 0.9f * keep(q));
        }
    }
}

// Without a fix there is no map to turn: the heading as a strip along the top.
constexpr float kStripY = -492.0f, kStripHalf = 360.0f, kStripSpan = 120.0f;   // degrees across
void compass_strip(Pen& pen, const craft_view& v, const Look& l) {
    const float hdg = v.heading, per = 2 * kStripHalf / kStripSpan;
    static const char* names[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    auto fade = [](float x) { return clamp01((kStripHalf - std::fabs(x)) / 90.0f); };
    const int first = (int)std::floor((hdg - kStripSpan / 2) / 5);
    for (int i = first; i * 5 <= hdg + kStripSpan / 2; i++) {
        const int d = ((i * 5) % 360 + 360) % 360;
        const float x = (i * 5 - hdg) * per, a = fade(x);
        if (a <= 0) continue;
        const bool named = d % 45 == 0, major = d % 15 == 0;
        pen.line({x, kStripY + 14}, {x, kStripY + (named ? 0.0f : major ? 5.0f : 9.0f)}, named ? 2.4f : 1.6f, l.text, a * 0.8f);
        char t[8];
        snprintf(t, sizeof(t), "%d", d);
        if (named) pen.text(names[d / 45], x, kStripY - 14, d % 90 ? 20.0f : 26.0f, 0, d == 0 ? l.accent : l.text, a);
        else if (d % 30 == 0 && std::fabs(x) > 40) pen.text(t, x, kStripY - 12, 16, 0, l.text, a * 0.7f);
    }
    pen.triangle({-8, kStripY + 30}, {8, kStripY + 30}, {0, kStripY + 17}, l.accent, 1);
    char t[8];
    snprintf(t, sizeof(t), "%03d", (int)std::lround(hdg + 360) % 360);
    pen.text(t, 0, kStripY + 46, 22, 0, l.text);
}

// side -1: left of the picture, its figures outside.
void tape(Pen& pen, const Look& l, float side, float value, float span, float step, const char* unit) {
    const float x = side * kTapeX, per = 2 * kTapeHalf / span;
    auto fade = [](float y) { return clamp01((kTapeHalf - std::fabs(y)) / 60.0f); };
    for (int i = -3; i < 3; i++) {
        const float y0 = kTapeHalf * (float)i / 3, y1 = kTapeHalf * (float)(i + 1) / 3;
        pen.line({x, y0}, {x, y1}, 2, l.text, std::max(0.0f, fade(y0)), std::max(0.0f, fade(y1)));
    }
    const int first = (int)std::floor((value - span / 2) / step);
    for (int i = first; (float)i * step <= value + span / 2; i++) {
        const float mark = (float)i * step, y = (value - mark) * per, a = fade(y);
        if (a <= 0) continue;
        const bool whole = i % 2 == 0;
        pen.line({x, y}, {x - side * (whole ? 16.0f : 9.0f), y}, 2, l.text, a);
        if (whole && std::fabs(y) > 48) {              // the figure itself sits in the middle
            char t[16];
            snprintf(t, sizeof(t), "%.0f", mark);
            pen.text(t, x + side * 16, y, 19, side < 0 ? 1 : -1, l.text, a * 0.85f);
        }
    }
    char t[16];
    snprintf(t, sizeof(t), "%.0f", std::fabs(value) < 0.5f ? 0.0f : value);
    pen.triangle({x + side * 4, 0}, {x + side * 15, -8}, {x + side * 15, 8}, l.accent, 1);
    pen.text(t, x + side * 26, 0, 40, side < 0 ? 1 : -1, l.text);
    pen.text(unit, x + side * 26, 36, 16, side < 0 ? 1 : -1, l.text, Pen::kQuiet);
}

// The ring map: a disc lying on the ground ahead of the pilot, heading up, at the
// bottom of the screen; its rim is the compass. Plane units are px of a disc of
// radius kRingR; ring() tilts them into screen px.
constexpr float kRingY = 485.0f, kRingR = 300.0f, kRingTilt = 0.85f, kRingEye = 1304.0f;

P on_ring(float right, float ahead) {
    const float s = kRingEye / (kRingEye + ahead * std::sin(kRingTilt));
    return {right * s, kRingY - ahead * std::cos(kRingTilt) * s};
}

void ring(Pen& pen, render::Canvas& canvas, const craft_view& v, int64_t now, const Look& l,
          bool home, float home_m, float home_deg, float metres, bool located) {
    const float hdg = v.heading, per = metres / kRingR;     // metres per plane unit
    // Landing: low and near home, the map gives way to the ground behind it
    // (to a tenth at 3 m, from 15 m); low far from home - a pass - keeps it.
    // The rim, the home arrow and the craft stay.
    float landing = 1.0f;
    if (home && view_fresh(v.altitude_at, now)) {
        const float low = clamp01((v.altitude - 3.0f) / 12.0f), far = clamp01((home_m - 40.0f) / 60.0f);
        landing = 0.1f + 0.9f * std::max(low, far);
    }
    // the map: rings of quads, clear over the craft (the ground under it is
    // what is looked at), fullest half way out, fading again to the rim
    if (located && l.map && l.map->image) {
        canvas.set_transform(l.mvp);
        const float k = l.frustum_h / 540.0f, h = hdg * kRad;
        constexpr int kRings = 8, kSegs = 48;
        for (int i = 0; i < kRings; i++)
            for (int j = 0; j < kSegs; j++) {
                float q[20];
                const int corner[4][2] = {{i, j}, {i, j + 1}, {i + 1, j}, {i + 1, j + 1}};
                for (int c = 0; c < 4; c++) {
                    const float r = kRingR * (float)corner[c][0] / kRings, t = 6.2832f * (float)corner[c][1] / kSegs;
                    const float right = r * std::sin(t), ahead = r * std::cos(t);
                    const float east = (right * std::cos(h) + ahead * std::sin(h)) * per;
                    const float north = (-right * std::sin(h) + ahead * std::cos(h)) * per;
                    const P s = on_ring(right, ahead);
                    q[5 * c] = s.x * k; q[5 * c + 1] = -s.y * k; q[5 * c + 2] = 0;
                    q[5 * c + 3] = l.map->u + east * l.map->du_east;
                    q[5 * c + 4] = l.map->v + north * l.map->dv_north;
                }
                const float r = (i + 0.5f) / kRings;
                const float a = (r < 0.55f ? 0.25f + 0.25f * r / 0.55f : 0.5f - 0.15f * (r - 0.55f) / 0.45f)
                              * (i == kRings - 1 ? 0.7f : 1.0f) * landing * l.fade;
                canvas.image_quad(l.map->image, q, 1, 1, 1, a);
            }
    }
    // the rim: a compass, a tick each 10 degrees, the points' letters outside
    static const char* const names[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    constexpr int kRim = 96;
    for (int i = 0; i < kRim; i++) {
        const float a0 = 6.2832f * i / kRim, a1 = 6.2832f * (i + 1) / kRim;
        pen.line(on_ring(kRingR * std::sin(a0), kRingR * std::cos(a0)), on_ring(kRingR * std::sin(a1), kRingR * std::cos(a1)), 3, l.accent, 0.85f);
    }
    for (int d = 0; d < 360; d += 10) {
        const float rel = std::remainder((float)d - hdg, 360.0f), s = std::sin(rel * kRad), c = std::cos(rel * kRad);
        const bool named = d % 45 == 0, major = d % 30 == 0 || named;
        const float r1 = kRingR + (named ? 22.0f : major ? 16.0f : 9.0f);
        pen.line(on_ring(kRingR * s, kRingR * c), on_ring(r1 * s, r1 * c), named ? 3.0f : 2.0f, l.text);
        const P at = on_ring((kRingR + 46) * s, (kRingR + 46) * c);
        char t[8];
        snprintf(t, sizeof(t), "%d", d);
        if (named) pen.text(names[d / 45], at.x, at.y, d % 90 ? 22.0f : 30.0f, 0, d == 0 ? l.accent : l.text);
        else if (major && std::fabs(rel) > 18) pen.text(t, at.x, at.y, 16, 0, l.text, 0.75f);
    }
    // one ring inside, at a round distance (once the craft is located)
    if (located) {
    const int ring_m = metres < 260 ? 100 : metres < 450 ? 200 : 250;
    const float rr = (float)ring_m / per;
    for (int i = 0; i < 72; i++) {
        const float a0 = 6.2832f * i / 72, a1 = 6.2832f * (i + 1) / 72;
        pen.line(on_ring(rr * std::sin(a0), rr * std::cos(a0)), on_ring(rr * std::sin(a1), rr * std::cos(a1)), 1.4f, l.accent, 0.35f);
    }
    {
        char t[16];
        snprintf(t, sizeof(t), "%d m", ring_m);
        const P at = on_ring(6, rr + 14);
        pen.text(t, at.x, at.y, 15, -1, l.accent, 0.75f);
    }
    }
    // the heading over the rim's front
    {
        const P top = on_ring(0, kRingR);
        pen.triangle({top.x - 8, top.y - 20}, {top.x + 8, top.y - 20}, {top.x, top.y - 5}, l.accent, 1);
        char t[8];
        snprintf(t, sizeof(t), "%03d", (int)std::lround(hdg) % 360);
        pen.text(t, top.x, top.y - 35, 24, 0, l.text);
    }
    // home: a point with a halo where it is; past the rim, an arrow on the rim
    // (along the screen's bottom where the rim is off it), the distance at its base
    if (home) {
        static const float lime[3] = {0.66f, 0.95f, 0.18f}, navy[3] = {0.04f, 0.09f, 0.16f};
        char t[16];
        if (home_m < 1000) snprintf(t, sizeof(t), "%.0f m", home_m);
        else               snprintf(t, sizeof(t), "%.2f km", home_m / 1000);
        const float s = std::sin(home_deg * kRad), c = std::cos(home_deg * kRad);
        const float hr = home_m / per, hx = hr * s, hy = hr * c;
        // on the map while the point is on it and on the screen (behind the craft
        // the ring runs off the screen's bottom): else the arrow along the edge
        if (home_m < metres * 0.92f && on_ring(hx, hy).y < 505) {
            auto disc = [&](float rad, const float* rgb, float alpha) {
                for (int i = 0; i < 28; i++) {
                    const float a0 = 6.2832f * i / 28, a1 = 6.2832f * (i + 1) / 28;
                    pen.triangle(on_ring(hx, hy), on_ring(hx + rad * std::cos(a0), hy + rad * std::sin(a0)),
                                 on_ring(hx + rad * std::cos(a1), hy + rad * std::sin(a1)), rgb, alpha);
                }
            };
            for (int i = 5; i >= 1; i--) disc(9.0f + 7.0f * (float)i, lime, 0.13f);
            disc(12, navy, 0.85f);
            disc(9, lime, 1);
            const P at = on_ring(hx, hy), craft = on_ring(0, 0);
            if ((std::fabs(at.x - craft.x) < 70 && std::fabs(at.y + 30 - craft.y) < 40) || at.y + 30 > 525)
                pen.text(t, at.x + 30, at.y, 22, -1, lime);
            else
                pen.text(t, at.x, at.y + 30, 22, 0, lime);
        } else {
            P tip = on_ring(kRingR * s, kRingR * c);
            const P in = on_ring((kRingR - 60) * s, (kRingR - 60) * c);
            float dx = tip.x - in.x, dy = tip.y - in.y;
            const float dl = std::hypot(dx, dy);
            dx /= dl; dy /= dl;
            const float bottom = 540.0f - 22;
            if (tip.y > bottom) tip.y = bottom;
            constexpr float kLen = 58, kHalf = 8;          // long and thin
            const P head{tip.x + dx * kLen * 0.5f, tip.y + dy * kLen * 0.5f};
            const P back{tip.x - dx * kLen * 0.5f, tip.y - dy * kLen * 0.5f};
            const P notch{back.x + dx * 10, back.y + dy * 10};
            const P lft{back.x - dy * kHalf, back.y + dx * kHalf}, rgt{back.x + dy * kHalf, back.y - dx * kHalf};
            pen.triangle(head, lft, notch, lime, 1);
            pen.triangle(head, rgt, notch, lime, 0.75f);
            // at its base, on the inside
            const P label{back.x - dx * 26, back.y - dy * 26};
            pen.text(t, label.x, label.y, 22, 0, lime);
        }
    }
    // the craft at the middle, laid on the map and drawn to its scale, as an
    // object of the map: an arrow kCraftM long on the ground (a real quad would
    // be a pixel), no smaller than reads
    {
        constexpr float kCraftM = 9.0f, kMinUnits = 11.0f;
        const float u = std::max(kCraftM / per, kMinUnits);   // plane units
        const P tip = on_ring(0, u), lft = on_ring(-0.63f * u, -0.63f * u), rgt = on_ring(0.63f * u, -0.63f * u),
                notch = on_ring(0, -0.3f * u);
        pen.triangle(tip, lft, notch, l.text, 1);
        pen.triangle(tip, rgt, notch, l.text, 0.6f);
    }
}

void boxes(Pen& pen, const craft_view& v, const Look& l) {
    static const char* const drone[10] = {"PERSON", "PERSON", "BIKE", "CAR", "VAN", "TRUCK", "TRIKE", "TRIKE", "BUS", "MOTO"};
    const float w = l.frustum_w / l.frustum_h * 540.0f;
    for (int i = 0; i < v.boxes_n; i++) {
        const view_box& b = v.boxes[i];
        auto x = [&](uint16_t u) { return ((float)u / 32767.5f - 1) * w; };
        auto y = [&](uint16_t u) { return ((float)u / 32767.5f - 1) * 540.0f; };
        const float x0 = x(b.x1), x1 = x(b.x2), y0 = y(b.y1), y1 = y(b.y2);
        if (x1 <= x0 || y1 <= y0) continue;
        const float* rgb = v.model == 1 || b.kind < 2 ? l.warn : l.accent;
        const float a = 0.45f + 0.55f * clamp01(((float)b.score - 25) / 50);
        const float cx = std::min(18.0f, (x1 - x0) * 0.35f), cy = std::min(18.0f, (y1 - y0) * 0.35f);
        for (int k = 0; k < 4; k++) {                  // corners: what is inside stays visible
            const P p{k & 1 ? x1 : x0, k & 2 ? y1 : y0};
            pen.line(p, {p.x + (k & 1 ? -cx : cx), p.y}, 2.4f, rgb, a);
            pen.line(p, {p.x, p.y + (k & 2 ? -cy : cy)}, 2.4f, rgb, a);
        }
        if (x1 - x0 < 34) continue;                    // small ones: no word over the neighbours
        pen.text(v.model == 1 ? "PERSON" : b.kind < 10 ? drone[b.kind] : "?", x0, y0 - 12, 14, -1, rgb, a);
    }
}

// the warnings, at the top of the picture (y from the centre, down)
constexpr float kWarnY = -400.0f;   // under the compass strip when it is there
void warnings(Pen& pen, const craft_view& v, int64_t now, const Look& l) {
    const bool craft = view_fresh(v.craft_at, now);
    const bool blink = now / 250000 % 2;
    if (craft && v.stall == 2) {
        if (blink) pen.text("STALL", 0, kWarnY, 44, 0, l.crit);
    } else if (craft && v.stall == 1) {
        pen.text("LOW SPEED", 0, kWarnY, 36, 0, l.warn);
    }
    const bool text = v.text_at && now - v.text_at < 10000000 && v.text_severity <= 4;
    const char* say = craft && v.warning[0] ? v.warning : text ? v.text : "";
    const int severity = say == v.text ? v.text_severity : v.severity;
    if (say[0]) pen.text(say, 0, kWarnY + 40, 26, 0, severity <= 3 ? l.crit : severity == 4 ? l.warn : l.text);
    // the camera holding its heat back (aalink lowers the rate and the frame
    // rate), under the craft's own warning
    const bool air = view_fresh(v.air_at, now);
    const bool hot = air && v.temperature != 127 && v.temperature >= 95;
    if (air && (v.reduced || hot))
        pen.text(v.reduced ? "REDUCING HEAT" : "CAMERA HOT", 0, kWarnY + (say[0] ? 74 : 40), 26, 0,
                 hot ? l.crit : l.warn);
}

}  // namespace

float ring_metres(const craft_view& v, int64_t now) {
    static float shown = 200;                          // eased: the zoom does not jump with each reading
    const float want = view_fresh(v.speed_at, now) ? std::clamp(120.0f + 4.0f * v.speed * 3.6f, 120.0f, 500.0f) : 200.0f;
    shown += (want - shown) * 0.08f;
    return shown;
}

void draw(render::Canvas& canvas, const craft_view& v, int64_t now, const Look& l) {
    if (!view_fresh(v.heard_at, now) || l.fade <= 0.004f) return;
    Pen pen(canvas, l);
    float metres = 0, degrees = 0;
    // where the craft is, only on a real fix: without it the ring is a compass alone,
    // no map, no distance ring, no home
    const bool located = view_fresh(v.gps_at, now) && v.fix >= 3 && v.sats >= 6;
    const bool home = located && craft_view_home(&v, now, &metres, &degrees);

    if (v.boxes_at && now - v.boxes_at < 500000) boxes(pen, v, l);
    const bool heading = view_fresh(v.heading_at, now);
    if (view_fresh(v.attitude_at, now)) attitude(pen, v, l, heading && located);
    // the map ring with a fix; without one, the compass along the top
    if (heading && located) ring(pen, canvas, v, now, l, home, metres, degrees, l.ring_m > 0 ? l.ring_m : ring_metres(v, now), located);
    else if (heading) compass_strip(pen, v, l);
    if (view_fresh(v.speed_at, now)) tape(pen, l, -1, v.speed * 3.6f, 40, 5, "km/h");
    {   // the G meter, always there: "-- G" while the load is not known; under
        // it, quiet, the most of this flight (since the craft armed): "MAX 2.5 G".
        // The load in the colour it has: amber from 3 G, red from 4 G
        static float most = 0;
        static int was_armed = 0;
        const bool armed = view_fresh(v.armed_at, now) && v.armed;
        if (armed && !was_armed) most = 0;
        was_armed = armed;
        const bool known = view_fresh(v.craft_at, now) && std::isfinite(v.g);
        const float g = known ? std::fabs(v.g) : 0;
        if (known) most = std::max(most, g);
        auto load = [&](float x) { return x >= 4 ? l.crit : x >= 3 ? l.warn : l.text; };
        char t[16];
        if (known) snprintf(t, sizeof(t), "%.1f", v.g);
        else snprintf(t, sizeof(t), "--");
        pen.reading(t, " G", -kTapeX - 26, kUnderTape, 26, 1, load(g), known ? 1.0f : 0.6f);
        if (most > 0) {
            snprintf(t, sizeof(t), "MAX %.1f G", most);
            pen.text(t, -kTapeX - 26, kUnderTape + 30, 20, 1, l.text, Pen::kQuiet);
        }
    }
    {   // each motor's rpm, in thousands, set out as the quad is seen from above:
        // Betaflight's order, 1 rear right, 2 front right, 3 rear left, 4 front left;
        // one motor (a wing): the one figure. "--" while none is known.
        const bool known = view_fresh(v.craft_at, now) && v.motors > 0;
        // beside the G figure, outboard of it, clear of the canopy below
        const float x = -kTapeX - 110, y = kUnderTape - 12;
        char t[16];
        auto k = [&](int i) { snprintf(t, sizeof(t), "%.1f", v.motor_rpm[i] / 1000.0f); return t; };
        if (known && v.motors == 4) {
            const int order[4] = {3, 1, 2, 0};   // FL FR / RL RR
            for (int j = 0; j < 4; j++)
                pen.text(k(order[j]), x - (j % 2 ? 0 : 58), y + 24 * (j / 2), 20, 1, v.motor_rpm[order[j]] ? l.text : l.crit);
            pen.text("kRPM", x - 120, y + 12, 15, 1, l.text, Pen::kQuiet);
        } else if (known) {
            snprintf(t, sizeof(t), "%.1f", v.motor_rpm[0] / 1000.0f);
            pen.reading(t, " kRPM", x, y + 12, 20, 1, l.text);
        } else pen.reading("--", " kRPM", x, y + 12, 20, 1, l.text, 0.6f);
    }
    if (view_fresh(v.altitude_at, now)) tape(pen, l, 1, v.altitude, 60, 10, "m");
    if (view_fresh(v.climb_at, now)) {
        char t[16];
        const float x = kTapeX + 26, up = v.climb >= 0 ? -1.0f : 1.0f;
        snprintf(t, sizeof(t), "%.1f", std::fabs(v.climb));
        if (std::fabs(v.climb) >= 0.25f)
            pen.triangle({x + 7, kUnderTape + up * 9}, {x, kUnderTape - up * 5}, {x + 14, kUnderTape - up * 5}, l.accent, 1);
        pen.reading(t, " m/s", x + 22, kUnderTape, 26, -1, l.text);
    }
    warnings(pen, v, now, l);
    pen.flush();
}

}  // namespace instruments
