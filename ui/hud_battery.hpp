#pragma once
// The batteries as the HUD shows them, on every receiver: the flight pack's
// CELL and SAG tracks and its low-battery warning (ALERTS > AIR UNIT > Battery), and the
// receiver's own supply. Numbers and words only - each engine draws them
// (the VRX Pro's canopy in hud/hud_canopy.cpp, the AR9311s' through
// Controller::hud_data), and the AR9311s' beeper sounds off the same levels.
#include <cstdint>

namespace kestrel_ui {
// The CELL track: 3.3 V empty, 4.2 V full; 0 with no reading.
float cell_level(float cell_v);

// The SAG track: how far the cell sits under the pack's rest (no-load)
// voltage - the drop under load, 0.5 V a full track. A cold pack resting at
// 3.6 V and held at 3.1 V for a minute is 0.5 V of sag the whole minute; the
// old 10 s average followed the loaded voltage down and read none.
//
// The rest voltage is taken while the pack is quiet: disarmed, or drawing
// under kQuietAmps where the current is known. Once quiet for kSettleUs, the
// median of the last kWindowUs of readings is the rest. Under load it can
// only come down (the pack empties as it flies; it never refills): with the
// current known, to V + I*R, R learned in the first kLearnUs of load after a
// quiet rest (smoothed over 3 s); without it, to the highest cell seen in the
// last kPeakUs (rest >= any reading, so a throttle chop pulls it down). A
// reading above the rest raises it. Disarmed, a cell kReplug off the rest
// is another pack: everything starts again. Lost link: the rest is kept for
// kForgetUs, so a dropout mid-flight keeps it, a pack swap does not.
//
// No rest yet (the link came up in the air, or no arm state and no current
// ever said quiet): the old way, under the cell's own 10 s average, which
// starts again after the link is lost or 5 s without a reading.
//
// The warning (warning()): while not disarmed and with a rest, sag >=
// kWarnSag, or sag >= kWarnLowSag with the loaded cell under kWarnCell,
// held kHoldUs; it clears once sag < kClearSag and (sag < kClearLowSag or
// the cell >= kClearCell), held kHoldUs, or at once on disarming. One
// punch-out does not raise it; a cold pack held under load does.
class CellSag {
public:
    static constexpr float kFull = 0.5f;               // V: a full track
    static constexpr float kQuietAmps = 1.5f;          // A: under this the pack is at rest
    static constexpr float kLoadAmps = 3.0f;           // A: R is learned over this
    static constexpr float kReplug = 0.15f;            // V a cell: another pack
    static constexpr uint64_t kSettleUs = 1000000;     // quiet this long: a rest
    static constexpr uint64_t kWindowUs = 3000000;     // its median over this
    static constexpr uint64_t kLearnUs = 5000000;      // R learned in this much load
    static constexpr uint64_t kPeakUs = 60000000;      // no current: the peak of this long
    static constexpr uint64_t kForgetUs = 30000000;    // unlinked this long: no rest
    static constexpr float kWarnSag = 0.40f, kClearSag = 0.30f;
    static constexpr float kWarnLowSag = 0.15f, kClearLowSag = 0.10f;
    static constexpr float kWarnCell = 3.30f, kClearCell = 3.40f;
    static constexpr uint64_t kHoldUs = 1000000;

    // Each frame: whether the link is up, and the cell as read now (have:
    // a fresh reading), with the arm state (-1 unknown, 0 disarmed, 1 armed)
    // and the current where known.
    void update(uint64_t now, bool linked, bool have, float cell_v,
                int arm = -1, bool have_amps = false, float amps = 0.0f);
    float level(float cell_v) const;
    // The sag in volts a cell (0 with no reading).
    float sag(float cell_v) const;
    float average() const { return avg_; }
    float rest() const { return ref_; }          // 0: none yet
    float resistance() const { return r_; }      // V/A a cell, 0: not learned
    bool warning() const { return warn_; }
private:
    void forget();
    float peak(uint64_t now) const;
    float avg_ = 0;
    uint64_t at_ = 0;
    struct Sample { uint64_t t; float v; };
    static constexpr int kSamples = 64;           // >= kWindowUs at one per 50 ms
    Sample win_[kSamples] = {};
    int n_ = 0;
    uint64_t quiet_since_ = 0, learn_until_ = 0, lost_at_ = 0, est_at_ = 0, r_at_ = 0;
    float ref_ = 0, r_ = 0, est_ = 0;
    static constexpr int kBuckets = 12;           // kPeakUs in 5 s buckets
    float peak_[kBuckets] = {};
    uint64_t bucket_[kBuckets] = {};
    bool warn_ = false;
    uint64_t on_since_ = 0, off_since_ = 0;
};

// The flight pack's warning, as the flight controller judges it (BfTelem::
// batt_alert, 1 low, 2 critical): 0 unless ALERTS > AIR UNIT > Battery shows it and the
// reading is fresh.
int pack_alert(bool warnings, bool fresh, int batt_alert);
// With the sag warning (CellSag::warning) as a low one beside it.
int pack_alert(bool warnings, bool fresh, int batt_alert, bool sag);
// Critical: the headline blinks, dimmed every other 200 ms.
bool pack_blink_dim(int alert, uint64_t now);
// The word the state slot shows: LOW BATT or LAND NOW, taking turns every
// 1.2 s with the state when there is one (`state`: ARMED, the flight
// timer...), the warning's turn first from `since` (when it began, so every
// receiver turns in step). nullptr: the state's turn, or no warning.
// sag_only: the alert is the sag warning's alone (the FC says nothing):
// HIGH SAG.
const char* pack_warning(int alert, bool state, uint64_t now, uint64_t since = 0, bool sag_only = false);
// When the warning began, kept by its caller: 0 while there is none, or
// while ARMED's hold has the slot (`hold`: the state change is read first).
inline uint64_t pack_warning_since(uint64_t since, int alert, bool hold, uint64_t now) {
    return alert <= 0 || hold ? 0 : since ? since : now;
}
// A warning's CELL track never reads empty: at least this much shows.
constexpr float kWarnedCellLevel = 0.12f;

// The receiver's own supply (HUD > Battery Type, Battery Cells, Voltage
// Offset). Its reading with the offset the user set: 0 with no reading.
int supply_calibrated_mv(int raw_mv, int offset_mv);
// Battery Cells on AUTO: the pack's cells, inferred from the highest voltage
// it has held (canopy::supply_cells), not from the voltage now - a 6S sagging
// under 21.5 V read as a healthy 5S, so the warning never came on 5S and 6S
// and went away again on 4S. A count only rises, and only once
// kSettle readings in a row say so (a spike is not a bigger pack); until
// the first has settled it is the reading's own.
class SupplyCells {
public:
    static constexpr int kSettle = 120;   // a second or two of HUD frames
    int update(float volts);              // the cells to judge this reading by, 0 with none
    int cells() const { return cells_; }
private:
    int cells_ = 0, rising_ = 0, agree_ = 0;
};
// The receiver's one supply, for every reader in the process (the HUD of
// either engine, the beeper).
int supply_auto_cells(float volts);
// 0 fine, 1 low, 2 critical, -1 no reading. Per cell, over the pack the user
// set (`cells` 1-6, `li_ion`), else the cells inferred (supply_auto_cells):
// LiPo 3.5 / 3.3 V a cell, Li-ion 3.3 / 3.1 V.
int supply_alert(int millivolts, int cells, bool li_ion);
} // namespace kestrel_ui
