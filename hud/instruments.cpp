#include "hud/instruments.hpp"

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
constexpr float kCompassY = -468.0f, kCompassHalf = 290.0f;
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

void attitude(Pen& pen, const craft_view& v, const Look& l) {
    const float c = std::cos(v.roll * kRad), s = std::sin(v.roll * kRad);
    // Rolled right, the world turns left.
    auto world = [&](float x, float y) { return P{x * c + y * s, -x * s + y * c}; };

    // The craft: a small fixed mark.
    pen.line({-34, 0}, {-14, 0}, 3, l.accent);
    pen.line({14, 0}, {34, 0}, 3, l.accent);
    pen.line({0, -3}, {0, 3}, 3, l.accent);

    for (int deg = -90; deg <= 90; deg += 10) {
        const float y = (v.pitch - (float)deg) * kPxPerDeg;
        const float a = clamp01((250.0f - std::fabs(y)) / 90.0f) * (deg ? 0.85f : 1.0f);
        if (a <= 0) continue;
        if (!deg) {
            pen.line(world(-70, y), world(-330, y), 3, l.text, a, 0);
            pen.line(world(70, y), world(330, y), 3, l.text, a, 0);
            continue;
        }
        const float tip = deg > 0 ? 12.0f : -12.0f;    // the ends point at the horizon
        for (float side : {-1.0f, 1.0f}) {
            if (deg > 0)
                pen.line(world(side * 90, y), world(side * 170, y), 2.4f, l.text, a * 0.5f, a);
            else                                       // below: dashed
                for (int i = 0; i < 3; i++)
                    pen.line(world(side * (90 + 30 * i), y), world(side * (110 + 30 * i), y), 2.4f, l.text, a * (0.5f + 0.25f * i));
            pen.line(world(side * 170, y), world(side * 170, y + tip), 2.4f, l.text, a);
            char t[8];
            snprintf(t, sizeof(t), "%d", std::abs(deg));
            const P p = world(side * 198, y);
            pen.text(t, p.x, p.y, 19, 0, l.text, a * 0.9f);
        }
    }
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
    pen.text(unit, x + side * 26, 36, 16, side < 0 ? 1 : -1, l.text, 0.85f);
}

void compass(Pen& pen, const craft_view& v, const Look& l, bool home, float home_deg) {
    const float per = 2 * kCompassHalf / 120.0f;
    auto fade = [](float x) { return clamp01((kCompassHalf - std::fabs(x)) / 90.0f); };
    for (int d = (int)std::floor((v.heading - 60) / 15) * 15; d <= v.heading + 60; d += 15) {
        const float x = ((float)d - v.heading) * per, a = fade(x);
        if (a <= 0) continue;
        const int way = ((d % 360) + 360) % 360;
        static const char* const names[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        const bool named = way % 45 == 0;
        pen.line({x, kCompassY - 22}, {x, kCompassY - (named ? 10.0f : 15.0f)}, 2, l.text, a);
        if (std::fabs(x) < 44) continue;               // the heading's own figure
        char t[8];
        if (!named) snprintf(t, sizeof(t), "%d", way);
        pen.text(named ? names[way / 45] : t, x, kCompassY + 8, named ? 22.0f : 17.0f, 0, l.text, named ? a : a * 0.8f);
    }
    char t[8];
    snprintf(t, sizeof(t), "%03d", (int)std::lround(v.heading) % 360);
    pen.triangle({0, kCompassY - 9}, {-8, kCompassY - 22}, {8, kCompassY - 22}, l.accent, 1);
    pen.text(t, 0, kCompassY + 10, 30, 0, l.text);
    if (home) {                                        // at the edge when it is further round
        const float x = std::clamp(home_deg * per, -kCompassHalf, kCompassHalf), y = kCompassY - 30;
        pen.line({x - 8, y}, {x, y - 8}, 3, l.accent);
        pen.line({x, y - 8}, {x + 8, y}, 3, l.accent);
        pen.line({x - 5.5f, y - 1}, {x - 5.5f, y + 6}, 2, l.accent);
        pen.line({x + 5.5f, y - 1}, {x + 5.5f, y + 6}, 2, l.accent);
    }
}

void way_home(Pen& pen, const Look& l, float metres, float degrees) {
    const float y = kCompassY + 66, s = std::sin(degrees * kRad), c = std::cos(degrees * kRad);
    auto turn = [&](float px, float py) { return P{-52 + px * c - py * s, y + px * s + py * c}; };
    pen.triangle(turn(0, -15), turn(-10, 12), turn(0, 6), l.accent, 1);
    pen.triangle(turn(0, -15), turn(10, 12), turn(0, 6), l.accent, 0.7f);
    char t[16];
    if (metres < 1000) snprintf(t, sizeof(t), "%.0f m", metres);
    else               snprintf(t, sizeof(t), "%.2f km", metres / 1000);
    pen.text(t, -28, y, 26, -1, l.text);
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

void warnings(Pen& pen, const craft_view& v, int64_t now, const Look& l) {
    const bool craft = view_fresh(v.craft_at, now);
    const bool blink = now / 250000 % 2;
    if (craft && v.stall == 2) {
        if (blink) pen.text("STALL", 0, 232, 44, 0, l.crit);
    } else if (craft && v.stall == 1) {
        pen.text("LOW SPEED", 0, 232, 36, 0, l.warn);
    }
    const bool text = v.text_at && now - v.text_at < 10000000 && v.text_severity <= 4;
    const char* say = craft && v.warning[0] ? v.warning : text ? v.text : "";
    const int severity = say == v.text ? v.text_severity : v.severity;
    if (say[0]) pen.text(say, 0, -258, 26, 0, severity <= 3 ? l.crit : severity == 4 ? l.warn : l.text);
}

}  // namespace

void draw(render::Canvas& canvas, const craft_view& v, int64_t now, const Look& l) {
    if (!view_fresh(v.heard_at, now) || l.fade <= 0.004f) return;
    Pen pen(canvas, l);
    float metres = 0, degrees = 0;
    const bool home = craft_view_home(&v, now, &metres, &degrees);

    if (v.boxes_at && now - v.boxes_at < 500000) boxes(pen, v, l);
    if (view_fresh(v.attitude_at, now)) attitude(pen, v, l);
    if (view_fresh(v.heading_at, now)) compass(pen, v, l, home, degrees);
    if (home) way_home(pen, l, metres, degrees);
    if (view_fresh(v.speed_at, now)) tape(pen, l, -1, v.speed * 3.6f, 40, 5, "km/h");
    if (view_fresh(v.craft_at, now) && std::isfinite(v.g)) {
        char t[16];
        snprintf(t, sizeof(t), "%.1f G", v.g);
        const float g = std::fabs(v.g);
        pen.text(t, -kTapeX - 26, kUnderTape, 26, 1, g >= 4 ? l.crit : g >= 3 ? l.warn : l.text);
    }
    if (view_fresh(v.altitude_at, now)) tape(pen, l, 1, v.altitude, 60, 10, "m");
    if (view_fresh(v.climb_at, now)) {
        char t[16];
        const float x = kTapeX + 26, up = v.climb >= 0 ? -1.0f : 1.0f;
        snprintf(t, sizeof(t), "%.1f m/s", std::fabs(v.climb));
        if (std::fabs(v.climb) >= 0.25f)
            pen.triangle({x + 7, kUnderTape + up * 9}, {x, kUnderTape - up * 5}, {x + 14, kUnderTape - up * 5}, l.accent, 1);
        pen.text(t, x + 22, kUnderTape, 26, -1, l.text);
    }
    if (view_fresh(v.gps_at, now)) {
        char t[16];
        snprintf(t, sizeof(t), "%d SAT", v.sats);
        pen.text(t, home ? 92.0f : 0.0f, kCompassY + 66, 20, home ? -1 : 0, v.fix < 3 ? l.crit : v.sats < 8 ? l.warn : l.text, 0.85f);
    }
    warnings(pen, v, now, l);
    pen.flush();
}

}  // namespace instruments
