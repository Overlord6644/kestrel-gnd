#include "ui/hud_battery.hpp"
#include "ui/canopy.hpp"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace kestrel_ui {
float cell_level(float cell_v) {
    return cell_v > 2.5f ? std::clamp((cell_v - 3.3f) / 0.9f, 0.0f, 1.0f) : 0.0f;
}

void CellSag::forget() {
    ref_ = r_ = est_ = 0;
    n_ = 0;
    quiet_since_ = learn_until_ = lost_at_ = est_at_ = r_at_ = 0;
    for (auto& b : bucket_) b = 0;
    warn_ = false; on_since_ = off_since_ = 0;
}

float CellSag::peak(uint64_t now) const {
    const uint64_t span = kPeakUs / kBuckets, id = now / span;
    float p = 0;
    for (int i = 0; i < kBuckets; ++i)
        if (bucket_[i] && bucket_[i] - 1 + kBuckets > id) p = std::max(p, peak_[i]);
    return p;
}

void CellSag::update(uint64_t now, bool linked, bool have, float cell_v, int arm, bool have_amps, float amps) {
    if (!linked) {
        avg_ = 0; at_ = 0;
        n_ = 0; quiet_since_ = learn_until_ = est_at_ = 0;
        warn_ = false; on_since_ = off_since_ = 0;
        if (ref_ && !lost_at_) lost_at_ = now ? now : 1;
        if (lost_at_ && now >= lost_at_ && now - lost_at_ >= kForgetUs) forget();
        return;
    }
    lost_at_ = 0;
    if (!have || cell_v <= 2.5f) return;
    // The old way, kept as the fallback with no rest.
    if (at_ == 0 || now < at_ || now - at_ >= 5000000ULL) avg_ = cell_v;
    else avg_ += (1.0f - std::exp(-float(now - at_) * 1e-6f / 10.0f)) * (cell_v - avg_);
    at_ = now;

    // Disarmed far off the rest: another pack.
    if (ref_ && arm == 0 && std::fabs(cell_v - ref_) > kReplug) forget();
    {
        const uint64_t id = now / (kPeakUs / kBuckets);
        const int i = int(id % kBuckets);
        if (bucket_[i] != id + 1) { bucket_[i] = id + 1; peak_[i] = cell_v; }   // +1: 0 is empty
        else peak_[i] = std::max(peak_[i], cell_v);
    }
    const bool quiet = arm == 0 || (have_amps && amps < kQuietAmps);
    if (quiet) {
        if (!quiet_since_ || now < quiet_since_) { quiet_since_ = now; n_ = 0; }
        if (n_ == 0 || now >= win_[n_ - 1].t + 50000) {
            if (n_ == kSamples) { std::copy(win_ + 1, win_ + n_, win_); --n_; }
            win_[n_++] = {now, cell_v};
        }
        int old = 0;
        while (old < n_ - 1 && now - win_[old].t > kWindowUs) ++old;
        if (old) { std::copy(win_ + old, win_ + n_, win_); n_ -= old; }
        if (now - quiet_since_ >= kSettleUs) {
            float v[kSamples];
            for (int i = 0; i < n_; ++i) v[i] = win_[i].v;
            std::nth_element(v, v + n_ / 2, v + n_);
            ref_ = v[n_ / 2];
            est_at_ = 0;
            learn_until_ = 0;   // set on leaving: the load after this rest teaches R
        }
    } else {
        if (quiet_since_ && ref_ && now - quiet_since_ >= kSettleUs) { learn_until_ = now + kLearnUs; r_at_ = 0; }
        quiet_since_ = 0; n_ = 0;
        if (ref_) {
            if (cell_v > ref_) ref_ = cell_v;   // the rest is at least what it reads
            const bool loaded = have_amps && amps >= kLoadAmps;
            if (loaded && learn_until_ && now < learn_until_) {
                const float r = std::clamp((ref_ - cell_v) / amps, 0.0f, 0.1f);
                if (!r_at_ || now < r_at_) r_ = r;
                else r_ += (1.0f - std::exp(-float(now - r_at_) * 1e-6f / 1.0f)) * (r - r_);
                r_at_ = now;
            } else if (loaded && r_ > 0) {
                const float e = cell_v + amps * r_;
                if (!est_at_ || now < est_at_) est_ = e;
                else est_ += (1.0f - std::exp(-float(now - est_at_) * 1e-6f / 3.0f)) * (e - est_);
                est_at_ = now;
                ref_ = std::min(ref_, std::max(est_, cell_v));
            } else if (!have_amps || r_ <= 0) {
                ref_ = std::min(ref_, peak(now));
            }
        }
    }

    // The warning, debounced both ways.
    if (!ref_ || arm == 0) { warn_ = false; on_since_ = off_since_ = 0; return; }
    const float s = ref_ - cell_v;
    const bool on = s >= kWarnSag || (s >= kWarnLowSag && cell_v < kWarnCell);
    const bool off = s < kClearSag && (s < kClearLowSag || cell_v >= kClearCell);
    if (!warn_) {
        off_since_ = 0;
        if (!on) on_since_ = 0;
        else if (!on_since_ || now < on_since_) on_since_ = now;
        else if (now - on_since_ >= kHoldUs) { warn_ = true; on_since_ = 0; }
    } else {
        on_since_ = 0;
        if (!off) off_since_ = 0;
        else if (!off_since_ || now < off_since_) off_since_ = now;
        else if (now - off_since_ >= kHoldUs) { warn_ = false; off_since_ = 0; }
    }
}

float CellSag::sag(float cell_v) const {
    if (cell_v <= 2.5f) return 0.0f;
    const float base = ref_ > 0 ? ref_ : avg_;
    return base > 0 ? std::max(0.0f, base - cell_v) : 0.0f;
}

float CellSag::level(float cell_v) const {
    return std::clamp(sag(cell_v) / kFull, 0.0f, 1.0f);
}

int pack_alert(bool warnings, bool fresh, int batt_alert) {
    return warnings && fresh ? std::clamp(batt_alert, 0, 2) : 0;
}

int pack_alert(bool warnings, bool fresh, int batt_alert, bool sag) {
    return std::max(pack_alert(warnings, fresh, batt_alert), warnings && fresh && sag ? 1 : 0);
}

bool pack_blink_dim(int alert, uint64_t now) { return alert == 2 && (now / 200000ULL) % 2ULL == 1ULL; }

const char* pack_warning(int alert, bool state, uint64_t now, uint64_t since, bool sag_only) {
    const uint64_t t = now >= since ? now - since : 0;
    if (alert <= 0 || (state && (t / 1200000ULL) % 2ULL == 1ULL)) return nullptr;
    return alert == 2 ? "LAND NOW" : sag_only ? "HIGH SAG" : "LOW BATT";
}

int supply_calibrated_mv(int raw_mv, int offset_mv) { return raw_mv > 0 ? std::max(0, raw_mv + offset_mv) : 0; }

int SupplyCells::update(float volts) {
    const int now = canopy::supply_cells(volts);
    if (now <= 0) return cells_;
    if (now <= cells_) { rising_ = agree_ = 0; return cells_; }
    if (now != rising_) { rising_ = now; agree_ = 0; }
    if (++agree_ >= kSettle) { cells_ = now; rising_ = agree_ = 0; }
    return cells_ ? cells_ : now;
}

int supply_auto_cells(float volts) {
    static std::mutex lock;
    static SupplyCells pack;
    std::lock_guard<std::mutex> hold(lock);
    return pack.update(volts);
}

int supply_alert(int millivolts, int cells, bool li_ion) {
    if (millivolts <= 0) return -1;
    const float volts = millivolts / 1000.0f;
    const int n = cells > 0 ? cells : supply_auto_cells(volts);
    return n > 0 ? canopy::cell_alert(volts / n, li_ion) : -1;
}
} // namespace kestrel_ui
