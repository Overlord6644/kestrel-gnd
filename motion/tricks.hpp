#pragma once
// Freestyle tricks, read from the air unit's camera IMU, and the points they score.
//
// ImuStream hands every sample here, on the IMU reader's thread: the camera's rates with the
// gyro's offset taken out, and its accelerometer (the Ascent Lite's ICM-40609-D, 1000 a second,
// +-2000 deg/s). Three parts:
//
//   TrickDetector  samples in, tricks out. The camera's rates are turned into the aircraft's
//                  (the camera's tilt on the airframe taken out) and cut into runs: one way
//                  round about one axis without stopping. Once nothing that turned with a run
//                  is still turning, the runs are read as tricks - whole turns about one axis
//                  (flips, rolls, yaw spins), or runs that go together (a trippy spin, a
//                  barrel roll, a split-S). Which way is down is followed through it all, from
//                  the gyro, set again from the accelerometer whenever the aircraft hangs still
//                  at 1 g: it tells a loop (over the top) from a steep orbit, and an inverted
//                  spin from a flat one. Plain code - no clock, no lock (tools/test/tricks_test).
//   TrickScore     the tricks of a flight: each one's points, combos (tricks landed within
//                  kComboMs of the last, their points multiplied by how many, up to x5), the
//                  flight's total, and the best flight ever.
//   Tricks         both behind a lock: fed by the IMU thread, armed and disarmed by the flight
//                  controller's MSP_STATUS (msp/msp_osd), read by the HUD (hud/hud_tricks.cpp).
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace bus { class Waker; }   // base/bus.hpp: Linux only, and only a pointer here (pcpilot's
                                 // fpvos_ui.dll builds the tricks on Windows)

namespace motion {

enum class TrickKind : uint8_t {
    kFlip,              // a turn about the pitch axis, quick: dir +1 back (nose up), -1 front
    kRoll,              // a turn about the roll axis: dir +1 right, -1 left
    kYawSpin,           // a quick turn about the yaw axis, upright
    kInvertedYawSpin,   // the same, upside down
    kPowerLoop,         // a slow turn about the pitch axis, over the top: dir +1 nose up, -1 front
    kBarrelRoll,        // a slow roll with the nose pulled up through it
    kTrippySpin,        // a yaw spin with a flip or a roll turning in it
    kSplitS,            // half a roll to inverted, then half a loop down, nose up
    kHalfMatty,         // half a roll to inverted, then the nose pushed through half a loop: out backwards
    kImmelmann,         // half a loop up, nose up, then half a roll back upright: out higher, facing back
    kOrbit,             // a banked circle about the vertical, slower than a spin: dir the way round
    kSideFlip,          // a quick turn about the pitch axis with the quad on its side
};

struct Trick {
    TrickKind kind = TrickKind::kFlip;
    int turns = 1;          // whole turns (yaw turns for a trippy spin; 1 for a split-S)
    int dir = 1;
    int points = 0;
    double deg = 0;         // how far it turned, on its own axis
    double secs = 0;        // how long it took
    double peak_dps = 0;    // its fastest rate, on its own axis
    int64_t end_us = 0;     // when it ended, air clock
    char name[32] = {0};    // "DOUBLE BACKFLIP"
};

// What one trick scores: a base for its kind, times its turns, and more for each turn after the
// first (a double is worth 3 singles, a triple 6, a quad 10). Rounded to tens.
int trick_points(TrickKind kind, int turns);
// Its name, as the HUD shows it: "BACKFLIP", "DOUBLE ROLL", "TRIPLE YAW SPIN", "5x FRONT FLIP".
void trick_name(TrickKind kind, int turns, int dir, char* out, size_t cap);

class TrickDetector {
public:
    // How far up the camera is tilted on the airframe, degrees (negative: down): msp_osd's.
    void set_cam_tilt(double deg);
    // One sample, air clock: the camera's rates (rad/s, x right, y down, z forward, the gyro's
    // offset removed) and its accelerometer (g, the same axes, reading up at rest).
    void sample(int64_t t_us, const double w_cam[3], const double a_cam[3]);
    // The next trick read, oldest first. False when there is none.
    bool take(Trick* out);
    // Runs in progress forgotten (a hole in the samples, the air clock restarted, the camera
    // turned over). Which way is down is kept unless `down` too.
    void reset(bool down = false);

    // Which way is down, aircraft axes (x right, y down, z forward): false while not known.
    bool down(double out[3]) const;
    // How long the aircraft has sat at rest - still, at 1 g, and without the motors' buzz on the
    // accelerometer: on the ground, not hovering - microseconds (0: not at rest).
    int64_t rest_us() const { return rest_us_; }

    enum Axis { kPitch = 0, kYaw = 1, kRoll = 2 };   // to_aircraft_rates' order
    // One way round about one axis, without stopping.
    struct Run {
        int axis = 0, sign = 0;
        double deg = 0;                 // how far, signed by sign: positive
        int64_t t0 = 0, t1 = 0;         // from the lead-in to the last sample still turning
        double peak = 0;                // deg/s
        double other[3] = {0, 0, 0};    // each axis's turning over the run, signed, degrees
        bool known = false;             // down was known when it started
        double down_y0 = 0;             // down's y when it started: 1 upright, -1 inverted
        double min_down_y = 1, mean_down_y = 0;
        double mean_side = 0;           // |down's x| over it: 1 on its side the whole way
        double vert = 0;                // how upright its axis stood (|down . axis|), by turning
        double secs() const { return (t1 - t0) * 1e-6; }
        double rate() const { const double s = secs(); return s > 0 ? deg / s : 0; }
    };

private:
    struct Track {                      // one axis
        bool active = false;
        Run r;
        double deg = 0;                 // the run's turning so far, its own way round
        double cum0[3] = {0, 0, 0};     // cum_ where it started, and at its last turning sample
        double cum1[3] = {0, 0, 0};
        double pre = 0;                 // the lead-in: turning one way above kPreDps
        int pre_sign = 0;
        int64_t pre_t0 = 0;
        double pre_cum[3] = {0, 0, 0};
        double wsum = 0, vsum = 0, dsum = 0, tsum = 0, xsum = 0;
    };
    void step_track(int a, double v, double dt, int64_t t, const double before[3]);
    void end_track(int a);
    void resolve(int64_t now);
    void classify(std::vector<Run>& group);
    void emit(TrickKind kind, int turns, int dir, int64_t t0, int64_t t1, double peak, double deg);
    // The turn about the vertical, for an orbit: slower than the runs start at, so followed apart.
    struct Orbit {
        bool active = false;
        int sign = 0;
        double deg = 0, peak = 0, tilt_sum = 0, tsum = 0, inv_sum = 0;
        int64_t t0 = 0, t1 = 0;
    };
    void step_orbit(const double w[3], double dt, int64_t t);
    void end_orbit();
    Orbit orbit_;

    double tilt_c_ = 1, tilt_s_ = 0;
    int64_t last_t_ = 0;
    bool have_last_ = false;
    double last_w_[3] = {0, 0, 0};      // aircraft rates, deg/s, of the last sample
    double w_lp_[3] = {0, 0, 0};        // and smoothed, with the accelerometer, for stillness
    double a_lp_[3] = {0, 0, 0};
    double vib_ = 1.0;                  // the accelerometer's buzz about a_lp_, g (smoothed)
    double cum_[3] = {0, 0, 0};         // each axis's turning since the start, degrees
    double down_[3] = {0, 1, 0};
    bool down_known_ = false;
    int64_t rest_us_ = 0;
    Track track_[3];
    std::vector<Run> pending_;          // runs ended, not read yet
    std::vector<Trick> out_;
};

// The tricks of one flight, and the best flight. Times are this machine's, milliseconds.
class TrickScore {
public:
    static constexpr int64_t kComboMs = 2500;   // the next trick within this joins the combo
    static constexpr int kMaxMult = 5;

    struct Combo { int n = 0, points = 0; int64_t last_ms = 0; };
    struct Flight {
        int score = 0, tricks = 0, best_combo = 0;
        char best_trick[32] = {0};
        int best_trick_points = 0;
        bool new_best = false;
    };

    void start(int64_t now_ms);          // a flight begins: its scores from nothing
    // A trick landed. Starts the flight if none is going.
    void add(const Trick& t, int64_t now_ms);
    // The combo banked once its time is up. True if that changed the score.
    bool tick(int64_t now_ms);
    // The flight is over: its combo banked. True if it had any trick.
    bool finish(int64_t now_ms);

    bool flying() const { return flying_; }
    const Flight& flight() const { return flight_; }
    const Combo& combo() const { return combo_; }
    static int mult(int n) { return n < 1 ? 1 : n > kMaxMult ? kMaxMult : n; }
    int best() const { return best_; }
    void set_best(int b) { best_ = b; }
    // The last combo banked: its points with the multiplier, how many tricks, when, and the
    // score before it (the HUD counts up from there).
    int banked_points = 0, banked_n = 0, score_before = 0;
    int64_t banked_ms = 0;

private:
    void bank(int64_t now_ms);
    bool flying_ = false;
    Flight flight_;
    Combo combo_;
    int best_ = 0;
};

// What the HUD draws from (Tricks::view).
struct TrickView {
    bool on = false;                     // HUD > Trick Score
    bool flying = false;                 // a flight is being scored
    int score = 0, best = 0, tricks = 0;
    // The combo being built: how many, their points before the multiplier, its multiplier,
    // when it began and when it banks.
    int combo_n = 0, combo_points = 0, combo_mult = 1;
    int64_t combo_until_ms = 0;
    // The newest trick, and when it was read.
    bool have_last = false;
    Trick last;
    int64_t last_ms = 0;
    // The last combo banked.
    int banked_points = 0, banked_n = 0, score_before = 0;
    int64_t banked_ms = 0;
    // The flight that ended, for its card.
    bool summary = false;
    int64_t summary_ms = 0;
    TrickScore::Flight ended;
};

// The flight controller's IMU (MSP_RAW_IMU), the trick reader's samples on a unit with no IMU
// on its camera (the Lite+, the P1 Air): kestrel-air polls it 50 times a second (20 before
// --fc-imu-hz), and the answers come over the radio with the rest of the MSP, in bursts. Each
// answer is put back on an even clock (the rate they come at, learned; the answers' arrival
// followed slowly), its rates turned into the camera's axes (Betaflight's are x forward, y left,
// z up, the aircraft's after its board alignment: no camera tilt to take out) and its
// accelerometer into g (Betaflight sends 512 or 1024 a g, by the sensor: learned when still).
// The gyro's units depend on the firmware (MSP_FC_VARIANT, gyro_per_dps): Betaflight sends the
// gyro chip's own counts (gyroRateDps: its deg/s over the chip's scale), 16.4 a deg/s for the
// MPU, ICM and BMI270 chips at their +-2000 deg/s - measured on a Lite+, a single power loop by
// hand read exactly 360 degrees at 16.4 - and about 14.3 for ST's LSM6DSO, which MSP does not
// name (13% low: inside the 50 degrees a turn may be short). INAV sends deg/s (lrintf of its
// gyroADCf). Taken as deg/s, Betaflight's made a wave of the wrist a flip.
class FcImuFeed {
public:
    // One answer, when it came (steady clock, us): accelerometer raw, gyro deg/s. Out: the
    // sample's time on the even clock, rates in rad/s and the specific force in g, camera axes.
    void convert(int64_t rx_us, const int16_t acc[3], const int16_t gyro[3], int64_t* t_us, double w[3],
                 double a[3]);
    void reset() { const double g = gyro_per_dps_; *this = FcImuFeed(); gyro_per_dps_ = g; }
    // The firmware's 4 letters (MSP_FC_VARIANT): its gyro units a deg/s. Betaflight's (and its
    // forks', Emuflight's not checked) by default; INAV's 1.
    static double gyro_per_dps(const char variant[4]);
    void set_gyro_per_dps(double g) { gyro_per_dps_ = g > 0 ? g : kGyroPerDps; }
    double gyro_per_dps() const { return gyro_per_dps_; }
    double period_us() const { return period_; }
    int acc_1g() const { return acc_1g_; }
    static constexpr int64_t kResyncUs = 150000;   // further off the clock than this: a hole
    static constexpr double kGyroPerDps = 16.4;   // Betaflight's MSP_RAW_IMU gyro units a deg/s

private:
    bool have_ = false;
    int64_t t_ = 0, last_rx_ = 0;
    int n_ = 0;
    double period_ = 20000;
    int acc_1g_ = 512;
    double gyro_per_dps_ = kGyroPerDps;
};

class Tricks {
public:
    static Tricks& get();

    // ImuStream, every sample (see TrickDetector::sample), with when its batch arrived here
    // (steady clock, ms).
    void sample(int64_t t_us, const double w_cam[3], const double a_cam[3], int64_t rx_ms);
    // MSP_RAW_IMU, each answer as it came (steady clock, us; see FcImuFeed). Ignored while the
    // camera's IMU is sending: a unit has one or the other.
    void sample_fc(int64_t rx_us, const int16_t acc[3], const int16_t gyro[3]);
    // Its gyro's units, from the firmware's name (FcImuFeed::gyro_per_dps).
    void set_fc_gyro_per_dps(double g);
    // ImuStream started over: runs in progress dropped.
    void restart();
    void set_cam_tilt(double deg);
    // MSP_STATUS: -1 not known, 0 disarmed, 1 armed. Arming starts a flight, disarming ends it.
    // With no arm state at all, a flight ends once the aircraft has sat at rest for 5 s.
    void set_armed(int armed, int64_t now_ms);
    // HUD > Trick Score. OFF: nothing is read or kept. AUTO: only an armed aircraft scores (with no
    // arm state at all, any). ON: it scores armed or not - a quad turned in the hand on the bench -
    // and while disarmed a flight ends, as with no arm state, after 5 s at rest.
    enum Mode : int { kOff = 0, kAuto = 1, kOn = 2 };
    void set_mode(Mode m);
    Mode mode() const { return static_cast<Mode>(mode_.load(std::memory_order_relaxed)); }
    bool enabled() const { return mode() != kOff; }
    void set_best(int points);
    int best() const;
    // A new best flight to save (settings: trick_best).
    bool take_best_to_save(int* points);
    // The trick library's record: how many times each entry (trick_moves()) has landed, and the
    // most turns it has landed with - kept in the settings, the changed ones handed out to save.
    static constexpr int kMoves = 16;
    struct MoveStat { int landed = 0, turns = 0; };
    void set_move_stat(int i, MoveStat s);
    MoveStat move_stat(int i) const;
    // The entries changed since last asked, as a bit mask (bit i: entry i).
    unsigned take_move_stats_to_save();
    // What the HUD draws; a combo whose time is up is banked first.
    TrickView view(int64_t now_ms);
    // Changes when the HUD has something new to show (a trick, a combo, a flight's end).
    uint32_t version() const { return ver_.load(std::memory_order_relaxed); }
    // Poked when version() changes. One watcher; nullptr to stop.
    void watch(bus::Waker* w);
    void test_reset();
    // A trick landed as if read (tools/test/hud_shot draws the HUD with them).
    void test_land(const Trick& t, int64_t now_ms);

    static constexpr int64_t kSummaryMs = 10000;   // the flight's card, after disarming
    static constexpr int64_t kRestEndUs = 5000000;  // no arm state: at rest this long ends a flight

private:
    Tricks() = default;
    void changed();
    void end_flight(int64_t now_ms);
    void sample_locked(int64_t t_us, const double w_cam[3], const double a_cam[3], int64_t rx_ms);

    mutable std::mutex mu_;
    TrickDetector det_;
    TrickScore score_;
    std::atomic<int> mode_{kAuto};
    int armed_ = -1;
    // Where the samples come from: the camera's IMU, or the flight controller's (fc_, no camera
    // tilt then). Switching drops what was turning.
    bool fc_ = false;
    double cam_tilt_ = 0;
    int64_t last_cam_ms_ = -1;
    FcImuFeed fc_feed_;
    bool have_last_ = false;
    Trick last_;
    int64_t last_ms_ = 0;
    bool summary_ = false;
    int64_t summary_ms_ = 0;
    TrickScore::Flight ended_;
    bool best_dirty_ = false;
    MoveStat moves_[kMoves];
    unsigned moves_dirty_ = 0;
    std::atomic<uint32_t> ver_{0};
    bus::Waker* waker_ = nullptr;
};

}  // namespace motion
