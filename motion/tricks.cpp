#include "motion/tricks.hpp"
#include "motion/trick_moves.hpp"
#ifdef __linux__
#include "base/bus.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace motion {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = 180.0 / kPi;

// A run starts when one axis turns one way faster than kStartDps (counted from where it passed
// kPreDps, its lead-in) and goes on while it keeps above kHoldDps, through pauses up to kPauseUs.
constexpr double kPreDps = 40.0;
constexpr double kStartDps[3] = { 120.0, 150.0, 150.0 };   // pitch (a power loop is slow), yaw, roll
constexpr double kHoldDps = 40.0;
constexpr int64_t kPauseUs = 120000;
constexpr int64_t kMaxRunUs = 8000000;
constexpr int64_t kHoleUs = 200000;        // a longer hole in the samples ends every run

// A whole turn short by up to kShortDeg still counts: pilots under-rotate, and a run's lead-in
// below kPreDps is not counted.
constexpr double kShortDeg = 50.0;
int turns_of(double deg) { return (int)((deg + kShortDeg) / 360.0); }
bool half_of(double deg) { return deg >= 140.0 && deg < 360.0 - kShortDeg; }

// A run ended is read kSettleUs later, once nothing that turned with it still turns; a half roll
// waits kSplitGapUs more, for the half loop of a split-S. kForceUs: read anyway.
constexpr int64_t kSettleUs = 250000;
constexpr int64_t kSplitGapUs = 500000;
constexpr int64_t kForceUs = 4000000;

// Yaw spins are quick (a slow turn all the way round is an orbit). Loops are slow, flips quick.
constexpr double kSpinMeanDps = 150.0, kSpinPeakDps = 250.0;
constexpr double kLoopMaxDps = 320.0, kLoopMinSecs = 1.2;
// A barrel roll: one slow roll with the nose pulled up through it.
constexpr double kBarrelMaxDps = 450.0, kBarrelMinSecs = 0.7, kBarrelPitchDeg = 120.0;
// A sideways flip: a flip with down along the wings (|down x|) this much of the way, and quick -
// a steep orbit is on its side too, pitching round the vertical, but at an orbit's pace.
constexpr double kSideDown = 0.7, kSideMinDps = 300.0;
// An orbit: turning one way about the vertical faster than kOrbitDps (through pauses up to
// kOrbitPauseUs), all the way round, banked kOrbitTilt..kOrbitTiltMax degrees on average and slower
// than a spin; at least kOrbitMinSecs.
constexpr double kOrbitDps = 20.0, kOrbitMaxDps = 240.0;
constexpr int64_t kOrbitPauseUs = 400000;
constexpr double kOrbitTilt = 20.0, kOrbitTiltMax = 110.0, kOrbitMinSecs = 1.5;

// Down, from the accelerometer, while the aircraft hangs still at 1 g (smoothed against the
// motors' vibration first): followed by the gyro the rest of the time.
constexpr double kStillDps = 20.0, kOneG = 0.06;
constexpr double kDownTau = 0.3, kSmoothTau = 0.03;
// At rest on the ground: still, and the motors off - the accelerometer quieter than this about
// its smoothed reading (flying, the motors shake the camera by a good fraction of a g).
constexpr double kQuietG = 0.05, kVibTau = 0.2;

int64_t overlap(const TrickDetector::Run& a, const TrickDetector::Run& b) {
    return std::min(a.t1, b.t1) - std::max(a.t0, b.t0);
}

bool is_half_roll(const TrickDetector::Run& r) {
    return r.axis == TrickDetector::kRoll && half_of(r.deg);
}

bool is_half_loop(const TrickDetector::Run& r) {
    return r.axis == TrickDetector::kPitch && half_of(r.deg);
}

// j is the half loop that may follow half roll m (a split-S, a half Matty), or the half roll
// that may follow half loop m (an Immelmann).
bool follows_half_roll(const TrickDetector::Run& m, const TrickDetector::Run& j) {
    if (is_half_roll(m) && j.axis == TrickDetector::kPitch) return j.t0 >= m.t0 && j.t0 <= m.t1 + kSplitGapUs;
    if (is_half_loop(m) && j.axis == TrickDetector::kRoll) return j.t0 >= m.t0 && j.t0 <= m.t1 + kSplitGapUs;
    return false;
}

// v turned by `ang` radians about unit axis k (Rodrigues).
void rotate(double v[3], const double k[3], double ang) {
    const double c = std::cos(ang), s = std::sin(ang);
    const double kv = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    const double x[3] = { k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0] };
    for (int i = 0; i < 3; i++) v[i] = v[i] * c + x[i] * s + k[i] * kv * (1 - c);
}

void normalise(double v[3]) {
    const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (n < 1e-9) { v[0] = 0; v[1] = 1; v[2] = 0; return; }
    for (int i = 0; i < 3; i++) v[i] /= n;
}

}  // namespace

// ---- points and names ---------------------------------------------------------------------

int trick_points(TrickKind kind, int turns) {
    int base = 100;
    switch (kind) {
        case TrickKind::kFlip:            base = 100; break;
        case TrickKind::kRoll:            base = 100; break;
        case TrickKind::kYawSpin:         base = 60;  break;
        case TrickKind::kInvertedYawSpin: base = 150; break;
        case TrickKind::kPowerLoop:       base = 200; break;
        case TrickKind::kBarrelRoll:      base = 150; break;
        case TrickKind::kTrippySpin:      base = 300; break;
        case TrickKind::kSplitS:          base = 120; break;
        case TrickKind::kHalfMatty:       base = 150; break;
        case TrickKind::kImmelmann:       base = 150; break;
        case TrickKind::kOrbit:           base = 50;  break;
        case TrickKind::kSideFlip:        base = 150; break;
    }
    const int n = std::max(1, turns);
    const double p = base * n * (1.0 + 0.5 * (n - 1));
    return (int)std::lround(p / 10.0) * 10;
}

void trick_name(TrickKind kind, int turns, int dir, char* out, size_t cap) {
    const char* what = "TRICK";
    switch (kind) {
        case TrickKind::kFlip:            what = dir > 0 ? "BACKFLIP" : "FRONT FLIP"; break;
        case TrickKind::kRoll:            what = "ROLL"; break;
        case TrickKind::kYawSpin:         what = "YAW SPIN"; break;
        case TrickKind::kInvertedYawSpin: what = "INVERTED YAW SPIN"; break;
        case TrickKind::kPowerLoop:       what = dir > 0 ? "POWER LOOP" : "FRONT LOOP"; break;
        case TrickKind::kBarrelRoll:      what = "BARREL ROLL"; break;
        case TrickKind::kTrippySpin:      what = "TRIPPY SPIN"; break;
        case TrickKind::kSplitS:          what = "SPLIT-S"; break;
        case TrickKind::kHalfMatty:       what = "HALF MATTY"; break;
        case TrickKind::kImmelmann:       what = "IMMELMANN"; break;
        case TrickKind::kOrbit:           what = "ORBIT"; break;
        case TrickKind::kSideFlip:        what = "SIDEWAYS FLIP"; break;
    }
    static const char* kTimes[] = { "", "", "DOUBLE ", "TRIPLE ", "QUAD " };
    if (turns <= 4) snprintf(out, cap, "%s%s", kTimes[std::max(turns, 0)], what);
    else            snprintf(out, cap, "%dx %s", turns, what);
}

// ---- the detector ----------------------------------------------------------------------------

void TrickDetector::set_cam_tilt(double deg) {
    tilt_c_ = std::cos(deg * kPi / 180.0);
    tilt_s_ = std::sin(deg * kPi / 180.0);
}

void TrickDetector::reset(bool down) {
    for (Track& k : track_) k = Track();
    pending_.clear();
    orbit_ = Orbit();
    have_last_ = false;
    rest_us_ = 0;
    if (down) {
        down_known_ = false;
        down_[0] = 0; down_[1] = 1; down_[2] = 0;
    }
}

bool TrickDetector::down(double out[3]) const {
    if (!down_known_) return false;
    for (int i = 0; i < 3; i++) out[i] = down_[i];
    return true;
}

bool TrickDetector::take(Trick* t) {
    if (out_.empty()) return false;
    *t = out_.front();
    out_.erase(out_.begin());
    return true;
}

void TrickDetector::sample(int64_t t, const double wc[3], const double ac[3]) {
    // The aircraft's axes, the camera's tilt taken out (to_aircraft_rates): x right, y down,
    // z forward; rates in deg/s - pitch nose up, yaw to the right, roll right side down.
    const double w[3] = { wc[0] * kDeg,
                          (wc[1] * tilt_c_ - wc[2] * tilt_s_) * kDeg,
                          (wc[1] * tilt_s_ + wc[2] * tilt_c_) * kDeg };
    const double a[3] = { ac[0], ac[1] * tilt_c_ - ac[2] * tilt_s_, ac[1] * tilt_s_ + ac[2] * tilt_c_ };

    if (have_last_ && t <= last_t_) return;                  // a repeat
    if (have_last_ && t - last_t_ > kHoleUs) {
        // Too long a hole to bridge: whatever was turning is lost. Down is kept, to be set
        // again at the next still moment.
        for (int i = 0; i < 3; i++) if (track_[i].active) end_track(i);
        end_orbit();
        for (Track& k : track_) { k.pre = 0; k.pre_sign = 0; }
        have_last_ = false;
    }
    if (!have_last_) {
        for (int i = 0; i < 3; i++) { last_w_[i] = w[i]; a_lp_[i] = a[i]; w_lp_[i] = w[i]; }
        vib_ = 1.0;
        last_t_ = t;
        have_last_ = true;
        return;
    }
    const int64_t dt_us = t - last_t_;
    const double dt = dt_us * 1e-6;
    // The turning over the step, the rate taken to go straight from one sample to the next
    // (across a hole too: a lost picture carries the samples of its 8-16 ms).
    double m[3];
    for (int i = 0; i < 3; i++) m[i] = 0.5 * (last_w_[i] + w[i]);

    // Down is fixed in the world: seen from the aircraft it turns the other way.
    {
        const double ang = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) * dt / kDeg;
        if (ang > 1e-9) {
            const double n = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
            const double k[3] = { m[0] / n, m[1] / n, m[2] / n };
            rotate(down_, k, -ang);
            normalise(down_);
        }
    }
    // Hanging still at 1 g, the accelerometer says which way is up.
    {
        const double ks = std::min(1.0, dt / kSmoothTau);
        double dev = 0;
        for (int i = 0; i < 3; i++) {
            a_lp_[i] += ks * (a[i] - a_lp_[i]);
            w_lp_[i] += ks * (w[i] - w_lp_[i]);
            dev += (a[i] - a_lp_[i]) * (a[i] - a_lp_[i]);
        }
        vib_ += std::min(1.0, dt / kVibTau) * (std::sqrt(dev) - vib_);
        const double wn = std::sqrt(w_lp_[0] * w_lp_[0] + w_lp_[1] * w_lp_[1] + w_lp_[2] * w_lp_[2]);
        const double an = std::sqrt(a_lp_[0] * a_lp_[0] + a_lp_[1] * a_lp_[1] + a_lp_[2] * a_lp_[2]);
        if (wn < kStillDps && std::fabs(an - 1.0) < kOneG) {
            const double g[3] = { -a_lp_[0] / an, -a_lp_[1] / an, -a_lp_[2] / an };
            if (!down_known_) {
                for (int i = 0; i < 3; i++) down_[i] = g[i];
                down_known_ = true;
            } else {
                const double kd = std::min(1.0, dt / kDownTau);
                for (int i = 0; i < 3; i++) down_[i] += kd * (g[i] - down_[i]);
                normalise(down_);
            }
            rest_us_ = vib_ < kQuietG ? rest_us_ + dt_us : 0;
        } else {
            rest_us_ = 0;
        }
    }

    double before[3];
    for (int i = 0; i < 3; i++) {
        before[i] = cum_[i];
        cum_[i] += m[i] * dt;
    }
    for (int i = 0; i < 3; i++) step_track(i, m[i], dt, t, before);
    if (down_known_) step_orbit(m, dt, t);
    for (int i = 0; i < 3; i++) last_w_[i] = w[i];
    last_t_ = t;
    resolve(t);
}

void TrickDetector::step_track(int a, double v, double dt, int64_t t, const double before[3]) {
    Track& k = track_[a];
    const int s = v > 0 ? 1 : -1;
    const double mag = std::fabs(v);
    // The lead-in: turning one way, above kPreDps.
    if (mag > kPreDps) {
        if (k.pre_sign != s) {
            k.pre_sign = s;
            k.pre = 0;
            k.pre_t0 = t;
            for (int i = 0; i < 3; i++) k.pre_cum[i] = before[i];
        }
        k.pre += mag * dt;
    } else {
        k.pre_sign = 0;
        k.pre = 0;
    }
    if (!k.active) {
        if (mag > kStartDps[a] && k.pre_sign == s) {
            k.active = true;
            k.r = Run();
            k.r.axis = a;
            k.r.sign = s;
            k.r.t0 = k.pre_t0;
            k.r.t1 = t;
            k.r.peak = mag;
            k.r.known = down_known_;
            k.r.down_y0 = down_[1];
            k.r.min_down_y = down_[1];
            k.deg = k.pre;
            for (int i = 0; i < 3; i++) { k.cum0[i] = k.pre_cum[i]; k.cum1[i] = cum_[i]; }
            k.wsum = k.vsum = k.dsum = k.tsum = k.xsum = 0;
        }
        return;
    }
    Run& r = k.r;
    k.deg += v * dt * r.sign;                   // its own way round, positive
    k.tsum += dt;
    k.dsum += down_[1] * dt;
    k.xsum += std::fabs(down_[0]) * dt;
    k.wsum += mag * dt;
    k.vsum += std::fabs(down_[a]) * mag * dt;
    r.min_down_y = std::min(r.min_down_y, down_[1]);
    if (s == r.sign && mag > kHoldDps) {
        r.t1 = t;
        r.peak = std::max(r.peak, mag);
        for (int i = 0; i < 3; i++) k.cum1[i] = cum_[i];
    }
    const bool reversed = s != r.sign && mag > kHoldDps;
    if (reversed || t - r.t1 > kPauseUs) {
        end_track(a);
    } else if (t - r.t0 > kMaxRunUs) {
        end_track(a);
        k.pre = 0;                              // still turning: counted from here again
        k.pre_t0 = t;
        for (int i = 0; i < 3; i++) k.pre_cum[i] = cum_[i];
    }
}

// The turn about the vertical (w . down: + to the right, seen from above), for an orbit.
void TrickDetector::step_orbit(const double w[3], double dt, int64_t t) {
    Orbit& o = orbit_;
    const double v = w[0] * down_[0] + w[1] * down_[1] + w[2] * down_[2];
    const double mag = std::fabs(v);
    const int s = v > 0 ? 1 : -1;
    if (o.active && mag > kOrbitDps && s != o.sign) end_orbit();     // turning back
    if (!o.active) {
        if (mag <= kOrbitDps) return;
        o = Orbit();
        o.active = true;
        o.sign = s;
        o.t0 = o.t1 = t;
    }
    if (mag > kOrbitDps) {
        o.deg += mag * dt;
        o.t1 = t;
        o.peak = std::max(o.peak, mag);
        // How far over: the angle between the aircraft's down and the world's.
        o.tilt_sum += std::acos(std::max(-1.0, std::min(1.0, down_[1]))) * kDeg * dt;
        o.tsum += dt;
    } else if (t - o.t1 > kOrbitPauseUs) {
        end_orbit();
    }
}

void TrickDetector::end_orbit() {
    Orbit o = orbit_;
    orbit_ = Orbit();
    if (!o.active || o.tsum <= 0) return;
    const double secs = (o.t1 - o.t0) * 1e-6, tilt = o.tilt_sum / o.tsum;
    const int n = turns_of(o.deg);
    if (n < 1 || secs < kOrbitMinSecs || o.deg / secs > kOrbitMaxDps) return;
    if (tilt < kOrbitTilt || tilt > kOrbitTiltMax) return;      // flat is a turn; over the top, not one
    emit(TrickKind::kOrbit, n, o.sign, o.t0, o.t1, o.peak, o.deg);
}

void TrickDetector::end_track(int a) {
    Track& k = track_[a];
    if (!k.active) return;
    k.active = false;
    Run r = k.r;
    r.deg = std::max(0.0, k.deg);
    for (int i = 0; i < 3; i++) r.other[i] = k.cum1[i] - k.cum0[i];
    r.mean_down_y = k.tsum > 0 ? k.dsum / k.tsum : r.down_y0;
    r.mean_side = k.tsum > 0 ? k.xsum / k.tsum : 0;
    r.vert = k.wsum > 0 ? k.vsum / k.wsum : 0;
    pending_.push_back(r);
}

void TrickDetector::resolve(int64_t now) {
    while (!pending_.empty()) {
        // The run that ended first, and what turned with it: runs overlapping it (and those
        // overlapping them), and the half loop after a half roll.
        size_t first = 0;
        for (size_t i = 1; i < pending_.size(); i++)
            if (pending_[i].t1 < pending_[first].t1) first = i;
        std::vector<bool> in(pending_.size(), false);
        in[first] = true;
        for (bool grew = true; grew;) {
            grew = false;
            for (size_t j = 0; j < pending_.size(); j++) {
                if (in[j]) continue;
                for (size_t m = 0; m < pending_.size(); m++) {
                    if (!in[m]) continue;
                    if (overlap(pending_[j], pending_[m]) > 0 || follows_half_roll(pending_[m], pending_[j]) ||
                        follows_half_roll(pending_[j], pending_[m])) {
                        in[j] = true;
                        grew = true;
                        break;
                    }
                }
            }
        }
        int64_t reach = 0, settled = 0;
        for (size_t j = 0; j < pending_.size(); j++) {
            if (!in[j]) continue;
            const bool half = is_half_roll(pending_[j]) || is_half_loop(pending_[j]);
            reach = std::max(reach, pending_[j].t1 + (half ? kSplitGapUs : 0));
            settled = std::max(settled, pending_[j].t1 + (half ? kSplitGapUs + kSettleUs : kSettleUs));
        }
        bool wait = now < settled;
        for (int a = 0; a < 3; a++)
            if (track_[a].active && track_[a].r.t0 < reach) wait = true;
        if (wait && now - pending_[first].t1 < kForceUs) return;

        std::vector<Run> group;
        std::vector<Run> rest;
        for (size_t j = 0; j < pending_.size(); j++) (in[j] ? group : rest).push_back(pending_[j]);
        pending_.swap(rest);
        classify(group);
    }
}

void TrickDetector::emit(TrickKind kind, int turns, int dir, int64_t t0, int64_t t1, double peak, double deg) {
    Trick tr;
    tr.kind = kind;
    tr.turns = turns;
    tr.dir = dir;
    tr.points = trick_points(kind, turns);
    tr.deg = deg;
    tr.secs = (t1 - t0) * 1e-6;
    tr.peak_dps = peak;
    tr.end_us = t1;
    trick_name(kind, turns, dir, tr.name, sizeof(tr.name));
    out_.push_back(tr);
}

void TrickDetector::classify(std::vector<Run>& g) {
    std::sort(g.begin(), g.end(), [](const Run& a, const Run& b) { return a.t1 < b.t1; });
    std::vector<bool> used(g.size(), false);
    auto secs_min = [](const Run& a, const Run& b) { return std::min(a.t1 - a.t0, b.t1 - b.t0); };

    // A trippy spin: a quick yaw spin with a whole flip or roll turning in it.
    {
        int y = -1;
        for (size_t j = 0; j < g.size(); j++)
            if (g[j].axis == kYaw && turns_of(g[j].deg) >= 1 && g[j].rate() >= kSpinMeanDps &&
                (y < 0 || g[j].deg > g[y].deg))
                y = (int)j;
        if (y >= 0) {
            bool with = false;
            for (size_t j = 0; j < g.size(); j++)
                if (g[j].axis != kYaw && turns_of(g[j].deg) >= 1 &&
                    overlap(g[j], g[y]) >= 0.4 * secs_min(g[j], g[y]))
                    with = true;
            if (with) {
                int64_t t0 = g[y].t0, t1 = g[y].t1;
                for (size_t j = 0; j < g.size(); j++)
                    if ((int)j == y || (g[j].axis != kYaw && overlap(g[j], g[y]) > 0)) {
                        used[j] = true;
                        t0 = std::min(t0, g[j].t0);
                        t1 = std::max(t1, g[j].t1);
                    }
                emit(TrickKind::kTrippySpin, turns_of(g[y].deg), g[y].sign, t0, t1, g[y].peak, g[y].deg);
            }
        }
    }
    // A barrel roll: one slow roll with the nose pulled up through it. The pitch runs inside it
    // are part of it.
    for (size_t j = 0; j < g.size(); j++) {
        const Run& r = g[j];
        if (used[j] || r.axis != kRoll || turns_of(r.deg) != 1) continue;
        if (r.rate() >= kBarrelMaxDps || r.secs() < kBarrelMinSecs || r.other[kPitch] < kBarrelPitchDeg) continue;
        used[j] = true;
        for (size_t p = 0; p < g.size(); p++)
            if (!used[p] && g[p].axis == kPitch && overlap(g[p], r) >= 0.5 * (g[p].t1 - g[p].t0))
                used[p] = true;
        emit(TrickKind::kBarrelRoll, 1, r.sign, r.t0, r.t1, r.peak, r.deg);
    }
    // An Immelmann: half a loop from upright pulling the nose up (over the top), then half a roll
    // back upright, starting before the loop is done or soon after.
    for (size_t p = 0; p < g.size(); p++) {
        const Run& q = g[p];
        if (used[p] || !is_half_loop(q) || q.sign < 0 || (q.known && q.down_y0 < 0.3)) continue;
        for (size_t j = 0; j < g.size(); j++) {
            const Run& r = g[j];
            if (used[j] || !is_half_roll(r) || (r.known && r.down_y0 > -0.3)) continue;
            if (r.t0 < q.t0 + (q.t1 - q.t0) * 4 / 10 || r.t0 > q.t1 + kSplitGapUs) continue;
            used[j] = used[p] = true;
            emit(TrickKind::kImmelmann, 1, q.sign, q.t0, r.t1, std::max(r.peak, q.peak), r.deg + q.deg);
            break;
        }
    }
    // A split-S: half a roll from upright, then half a loop pulling the nose up (down, in the
    // world) - starting before the roll is done or soon after. Pushing the nose through instead
    // (forward, under) is a half Matty: out flying backwards.
    for (size_t j = 0; j < g.size(); j++) {
        const Run& r = g[j];
        if (used[j] || !is_half_roll(r) || (r.known && r.down_y0 < 0.3)) continue;
        for (size_t p = 0; p < g.size(); p++) {
            const Run& q = g[p];
            if (used[p] || q.axis != kPitch || q.deg < 120.0 || turns_of(q.deg) >= 1) continue;
            if (q.t0 < r.t0 + (r.t1 - r.t0) * 4 / 10 || q.t0 > r.t1 + kSplitGapUs) continue;
            used[j] = used[p] = true;
            emit(q.sign > 0 ? TrickKind::kSplitS : TrickKind::kHalfMatty, 1, r.sign, r.t0, q.t1,
                 std::max(r.peak, q.peak), r.deg + q.deg);
            break;
        }
    }
    // The rest, one by one: whole turns about one axis.
    for (size_t j = 0; j < g.size(); j++) {
        if (used[j]) continue;
        const Run& r = g[j];
        const int n = turns_of(r.deg);
        if (n < 1) continue;
        switch (r.axis) {
            case kYaw:
                // A slow turn all the way round is an orbit, not a spin.
                if (r.rate() < kSpinMeanDps || r.peak < kSpinPeakDps) break;
                emit(r.known && r.mean_down_y < -0.4 ? TrickKind::kInvertedYawSpin : TrickKind::kYawSpin,
                     n, r.sign, r.t0, r.t1, r.peak, r.deg);
                break;
            case kRoll:
                emit(TrickKind::kRoll, n, r.sign, r.t0, r.t1, r.peak, r.deg);
                break;
            case kPitch:
                // On its side the whole way: the flip turns about the vertical - a sideways flip,
                // not the orbit the next test would take it for.
                if (r.known && r.mean_side > kSideDown && r.rate() >= kSideMinDps) {
                    emit(TrickKind::kSideFlip, n, r.sign, r.t0, r.t1, r.peak, r.deg);
                    break;
                }
                // Pitching round while banked steeply is turning about the vertical (an orbit, a
                // carve): it never goes over the top. A flip or a loop does.
                if (r.known && (r.vert > 0.6 || r.min_down_y > 0.0)) break;
                if (r.secs() >= kLoopMinSecs && r.rate() < kLoopMaxDps)
                    emit(TrickKind::kPowerLoop, n, r.sign, r.t0, r.t1, r.peak, r.deg);
                else
                    emit(TrickKind::kFlip, n, r.sign, r.t0, r.t1, r.peak, r.deg);
                break;
        }
    }
    // Tricks out in the order they ended.
    std::stable_sort(out_.begin(), out_.end(), [](const Trick& a, const Trick& b) { return a.end_us < b.end_us; });
}

// ---- the score -------------------------------------------------------------------------------

void TrickScore::start(int64_t) {
    flying_ = true;
    flight_ = Flight();
    combo_ = Combo();
    banked_points = banked_n = score_before = 0;
    banked_ms = 0;
}

void TrickScore::add(const Trick& t, int64_t now_ms) {
    if (!flying_) start(now_ms);
    tick(now_ms);
    combo_.n++;
    combo_.points += t.points;
    combo_.last_ms = now_ms;
    flight_.tricks++;
    if (t.points > flight_.best_trick_points) {
        flight_.best_trick_points = t.points;
        snprintf(flight_.best_trick, sizeof(flight_.best_trick), "%s", t.name);
    }
}

bool TrickScore::tick(int64_t now_ms) {
    if (!combo_.n || now_ms - combo_.last_ms <= kComboMs) return false;
    bank(now_ms);
    return true;
}

bool TrickScore::finish(int64_t now_ms) {
    if (!flying_) return false;
    if (combo_.n) bank(now_ms);
    flying_ = false;
    return flight_.tricks > 0;
}

void TrickScore::bank(int64_t now_ms) {
    const int pts = combo_.points * mult(combo_.n);
    score_before = flight_.score;
    banked_points = pts;
    banked_n = combo_.n;
    banked_ms = now_ms;
    flight_.score += pts;
    if (combo_.n >= 2) flight_.best_combo = std::max(flight_.best_combo, pts);
    combo_ = Combo();
    if (flight_.score > best_) {
        best_ = flight_.score;
        flight_.new_best = true;
    }
}

// ---- for the HUD -------------------------------------------------------------------------------

Tricks& Tricks::get() {
    static Tricks t;
    return t;
}

void Tricks::changed() {
    ver_.fetch_add(1, std::memory_order_relaxed);
#ifdef __linux__
    if (waker_) waker_->poke();
#endif
}

void Tricks::watch(bus::Waker* w) {
    std::lock_guard<std::mutex> l(mu_);
    waker_ = w;
}

void FcImuFeed::convert(int64_t rx_us, const int16_t acc[3], const int16_t gyro[3], int64_t* t_us, double w[3],
                        double a[3]) {
    if (!have_ || rx_us - last_rx_ > kResyncUs || rx_us < last_rx_) {
        t_ = rx_us;
        have_ = true;
    } else {
        // The rate they come at: the mean gap, bursts and all - straight for the first few,
        // then slowly.
        const double gap = (double)(rx_us - last_rx_);
        n_++;
        period_ += (gap - period_) / (n_ < 16 ? n_ : 32);
        if (period_ < 5000) period_ = 5000;
        const double pred = (double)t_ + period_;
        const double err = (double)rx_us - pred;
        if (std::fabs(err) > kResyncUs) t_ = rx_us;
        else t_ = (int64_t)(pred + 0.05 * err);
    }
    last_rx_ = rx_us;
    *t_us = t_;
    // Still: the accelerometer's length is 1 g, and says which scale it is in.
    const double still = 10 * gyro_per_dps_;
    if (std::abs(gyro[0]) < still && std::abs(gyro[1]) < still && std::abs(gyro[2]) < still) {
        const double m = std::sqrt((double)acc[0] * acc[0] + (double)acc[1] * acc[1] + (double)acc[2] * acc[2]);
        for (int g : { 256, 512, 1024, 2048, 4096 })
            if (std::fabs(m / g - 1.0) < 0.15) acc_1g_ = g;
    }
    // Betaflight's x forward, y left, z up into the camera's x right, y down, z forward - as the
    // reactive HUD takes its rates (MspOsd::fc_rate_locked).
    const double r = kPi / 180.0 / gyro_per_dps_;
    w[0] = -gyro[1] * r;
    w[1] = -gyro[2] * r;
    w[2] = gyro[0] * r;
    a[0] = -(double)acc[1] / acc_1g_;
    a[1] = -(double)acc[2] / acc_1g_;
    a[2] = (double)acc[0] / acc_1g_;
}

double FcImuFeed::gyro_per_dps(const char variant[4]) {
    if (!std::memcmp(variant, "INAV", 4)) return 1.0;
    return kGyroPerDps;
}

void Tricks::set_fc_gyro_per_dps(double g) {
    std::lock_guard<std::mutex> l(mu_);
    fc_feed_.set_gyro_per_dps(g);
}

void Tricks::sample(int64_t t_us, const double w_cam[3], const double a_cam[3], int64_t rx_ms) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> l(mu_);
    last_cam_ms_ = rx_ms;
    if (fc_) {
        fc_ = false;
        det_.reset(true);
        det_.set_cam_tilt(cam_tilt_);
    }
    sample_locked(t_us, w_cam, a_cam, rx_ms);
}

void Tricks::sample_fc(int64_t rx_us, const int16_t acc[3], const int16_t gyro[3]) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> l(mu_);
    const int64_t rx_ms = rx_us / 1000;
    if (last_cam_ms_ >= 0 && rx_ms - last_cam_ms_ < 1000) return;     // the camera's is sending
    if (!fc_) {
        fc_ = true;
        det_.reset(true);
        det_.set_cam_tilt(0);
        fc_feed_.reset();                   // the firmware's gyro units kept
    }
    int64_t t;
    double w[3], a[3];
    fc_feed_.convert(rx_us, acc, gyro, &t, w, a);
    sample_locked(t, w, a, rx_ms);
}

void Tricks::sample_locked(int64_t t_us, const double w_cam[3], const double a_cam[3], int64_t rx_ms) {
    det_.sample(t_us, w_cam, a_cam);
    bool any = false;
    Trick tr;
    while (det_.take(&tr)) {
        if (armed_ == 0 && mode() != kOn) continue;   // disarmed: in a hand, not flying
        score_.add(tr, rx_ms);
        const int mi = trick_move_index(tr.kind, tr.dir);
        if (mi >= 0 && mi < kMoves) {
            moves_[mi].landed++;
            moves_[mi].turns = std::max(moves_[mi].turns, tr.turns);
            moves_dirty_ |= 1u << mi;
        }
        last_ = tr;
        have_last_ = true;
        last_ms_ = rx_ms;
        summary_ = false;
        any = true;
        printf("tricks: %s +%d (%.0f deg in %.2f s, peak %.0f deg/s)\n", tr.name, tr.points, tr.deg, tr.secs,
               tr.peak_dps);
    }
    if (score_.tick(rx_ms)) any = true;
    // Not armed - no arm state, or a flight scored disarmed (ON): it is over once the aircraft has
    // sat at rest a while (landed, put down on the bench).
    if (armed_ != 1 && score_.flying() && det_.rest_us() >= kRestEndUs) {
        end_flight(rx_ms);
        any = true;
    }
    if (any) changed();
}

void Tricks::restart() {
    std::lock_guard<std::mutex> l(mu_);
    det_.reset(true);
}

void Tricks::set_cam_tilt(double deg) {
    std::lock_guard<std::mutex> l(mu_);
    cam_tilt_ = deg;
    if (!fc_) det_.set_cam_tilt(deg);       // the flight controller's axes have no camera tilt
}

void Tricks::set_armed(int armed, int64_t now_ms) {
    std::lock_guard<std::mutex> l(mu_);
    if (armed == armed_) return;
    const int was = armed_;
    armed_ = armed;
    if (armed == 1) {
        // A flight: its scores from nothing, and nothing turning yet.
        score_.start(now_ms);
        det_.reset(false);
        have_last_ = false;
        summary_ = false;
        changed();
    } else if (armed == 0 && was == 1) {
        end_flight(now_ms);
        changed();
    }
}

void Tricks::end_flight(int64_t now_ms) {
    if (!score_.finish(now_ms)) return;
    ended_ = score_.flight();
    summary_ = true;
    summary_ms_ = now_ms;
    if (ended_.new_best) best_dirty_ = true;
    printf("tricks: flight over - %d points, %d tricks, best combo %d, best trick %s%s\n", ended_.score,
           ended_.tricks, ended_.best_combo, ended_.best_trick, ended_.new_best ? " - a new best" : "");
}

void Tricks::set_mode(Mode m) {
    std::lock_guard<std::mutex> l(mu_);
    if (m == mode()) return;
    mode_.store(m);
    if (m == kOff) {
        // Off mid-flight: nothing kept, nothing shown; the best stays.
        const int best = score_.best();
        score_ = TrickScore();
        score_.set_best(best);
        det_.reset(true);
        have_last_ = false;
        summary_ = false;
    }
    changed();
}

void Tricks::set_best(int points) {
    std::lock_guard<std::mutex> l(mu_);
    score_.set_best(std::max(0, points));
}

int Tricks::best() const {
    std::lock_guard<std::mutex> l(mu_);
    return score_.best();
}

void Tricks::set_move_stat(int i, MoveStat s) {
    std::lock_guard<std::mutex> l(mu_);
    if (i >= 0 && i < kMoves) moves_[i] = s;
}

Tricks::MoveStat Tricks::move_stat(int i) const {
    std::lock_guard<std::mutex> l(mu_);
    return i >= 0 && i < kMoves ? moves_[i] : MoveStat();
}

unsigned Tricks::take_move_stats_to_save() {
    std::lock_guard<std::mutex> l(mu_);
    const unsigned m = moves_dirty_;
    moves_dirty_ = 0;
    return m;
}

bool Tricks::take_best_to_save(int* points) {
    std::lock_guard<std::mutex> l(mu_);
    if (!best_dirty_) return false;
    best_dirty_ = false;
    *points = score_.best();
    return true;
}

TrickView Tricks::view(int64_t now_ms) {
    std::lock_guard<std::mutex> l(mu_);
    if (score_.tick(now_ms)) changed();
    if (summary_ && now_ms - summary_ms_ > kSummaryMs) summary_ = false;
    TrickView v;
    v.on = enabled();
    v.flying = score_.flying();
    v.score = score_.flight().score;
    v.tricks = score_.flight().tricks;
    v.best = score_.best();
    const TrickScore::Combo& c = score_.combo();
    v.combo_n = c.n;
    v.combo_points = c.points;
    v.combo_mult = TrickScore::mult(c.n);
    v.combo_until_ms = c.n ? c.last_ms + TrickScore::kComboMs : 0;
    v.have_last = have_last_;
    v.last = last_;
    v.last_ms = last_ms_;
    v.banked_points = score_.banked_points;
    v.banked_n = score_.banked_n;
    v.score_before = score_.score_before;
    v.banked_ms = score_.banked_ms;
    v.summary = summary_;
    v.summary_ms = summary_ms_;
    v.ended = ended_;
    return v;
}

void Tricks::test_land(const Trick& t, int64_t now_ms) {
    std::lock_guard<std::mutex> l(mu_);
    score_.add(t, now_ms);
    last_ = t;
    have_last_ = true;
    last_ms_ = now_ms;
    summary_ = false;
    changed();
}

void Tricks::test_reset() {
    std::lock_guard<std::mutex> l(mu_);
    det_ = TrickDetector();
    score_ = TrickScore();
    mode_.store(kAuto);
    armed_ = -1;
    fc_ = false;
    cam_tilt_ = 0;
    last_cam_ms_ = -1;
    fc_feed_ = FcImuFeed();
    have_last_ = false;
    summary_ = false;
    best_dirty_ = false;
    for (MoveStat& m : moves_) m = MoveStat();
    moves_dirty_ = 0;
}

}  // namespace motion
