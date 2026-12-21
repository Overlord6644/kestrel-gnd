#pragma once
// Board support: the facts of one box, and no logic. Each box kestrel-gnd
// runs on has one Board, filled in its own file (bsp/vrx_pro.cpp, ...); the
// build picks the box (KESTREL_BOARD) and compiles only its file in.
//
// A path left empty means the box has no such thing; code reading it treats
// that as "not fitted", exactly as it treats a path it can't open.

#include <cstddef>

namespace bsp {

// The front panel's keys, in the order VrxButtons numbers them.
enum PanelKey : int { kKeyUp, kKeyDown, kKeyLeft, kKeyRight, kKeyOk, kKeyRec, kKeyEsc };

// A raw IIO ADC channel and how its counts become millivolts at the pin:
// mV = raw * ref_mv / full_raw.
struct AdcChannel {
    const char *path;
    int ref_mv;
    int full_raw;
};

// Several keys on one resistor ladder: each key pulls the channel to its own
// voltage; nothing below floor_mv is a key, and a reading counts as a key
// within tolerance_mv of its centre.
struct AdcKey { PanelKey key; int mv; };
struct AdcLadder {
    AdcChannel adc;
    int floor_mv;
    int tolerance_mv;
    const AdcKey *keys;
    size_t n_keys;
};

// One key alone on a channel that idles high; a press pulls it below
// press_max_mv.
struct AdcButton {
    AdcChannel adc;
    int press_max_mv;
};

// The box's own supply voltage behind a divider:
// supply_mV = mean(pin_mV over `average` samples) * divider - offset_mv.
struct SupplyAdc {
    AdcChannel adc;
    int divider;
    int offset_mv;
    int average;
};

// The box's supply as the kernel already gives it, in millivolts: a hwmon
// device found by its name, and the input file in it. offset_mv is taken off
// after. A box whose kernel has neither leaves name empty.
// The SoC's temperature, in millidegrees: a fixed sysfs file (a thermal
// zone), or a hwmon device found by its name and the input file in it. A box
// with neither leaves both empty.
struct Temperature {
    const char *path;           // "/sys/class/thermal/thermal_zone0/temp"
    const char *hwmon;          // hwmon "name": "ar9311_temp"
    const char *input;          // "temp1_input"
};

struct SupplyHwmon {
    const char *name;           // hwmon "name": "vin_hwmon", "ar9311_temp"
    const char *input;          // "in1_input", "in0_input"
    int offset_mv;
};

// A beeper on one PWM channel, driven through sysfs: the controller as its
// device is named (/sys/class/pwm/pwmchipN/device), a channel, the tone's
// period and the duty cycle that sets its loudness. alert_period_ns, when
// set, is the higher pitch of the critical alarm. A box without one leaves
// controller empty, and so does one whose device tree lacks the controller.
struct BeeperPwm {
    const char *controller;
    unsigned channel;
    unsigned period_ns;
    unsigned duty_pct;
    unsigned alert_period_ns;
};

// The box's beeper. A box whose variants wire it differently (the VRX Pro2)
// names the ADC channel that tells them apart and, for a pin voltage in
// [variant_min_mv, variant_max_mv), the beeper that variant has instead.
struct Beeper {
    BeeperPwm  pwm;
    AdcChannel variant_adc;
    int        variant_min_mv;
    int        variant_max_mv;
    BeeperPwm  variant_pwm;
};

struct Radio {
    // The Open8030 radio firmware this box uploads when Open8030 is chosen;
    // its presence on the unit is what makes Open8030 selectable.
    const char *open8030_fw;
    // Startup bandwidth cap when no user choice is saved.
    int default_max_bw_mhz = 40;
};

// A radio's key input (platform/rc_buttons.hpp): one pin, read either by its
// UART or as a GPIO.
struct RemotePort {
    const char *uart;          // its tty, e.g. /dev/ttyS0
    const char *uart_device;   // the UART's platform device, rebound to give it the pin back
    const char *uart_driver;   // and that device's driver, in /sys/bus/platform/drivers
    const char *gpiochip;      // the pin as a GPIO: its chip
    int gpio_line;             // and its line on that chip
    int gpio_tx_line;          // the TX pin's line, for haptics back to the radio; -1 for none
};

struct Board {
    const char *name;
    AdcLadder   buttons;        // front panel
    AdcButton   bind;           // the bind key
    SupplyAdc   supply;         // battery / input voltage
    Temperature temperature;    // the SoC's (platform/temperature.hpp)
    Radio       radio;
    // The supply where the kernel gives it (platform/supply.hpp reads these,
    // in order, when `supply` above has no ADC path), and the beeper
    // (platform/pwm_beeper.hpp). One runtime serves every unit of a family:
    // a unit without the hwmon device or the PWM controller has none.
    SupplyHwmon supply_hwmon[2];
    Beeper      beeper;
    // The pin a radio's keys come in on (platform/rc_buttons.hpp): its UART,
    // for CRSF or SBUS, and the same pin as a GPIO, to time PPM's edges.
    // All null where the box has none.
    RemotePort  remote;
};

// Counts on `adc` to millivolts at the pin.
inline int adc_mv(const AdcChannel &adc, int raw) {
    return (int)((long)raw * adc.ref_mv / adc.full_raw);
}

// The supply voltage from the mean pin voltage over `average` samples.
inline int supply_mv(const SupplyAdc &s, int avg_pin_mv) {
    return avg_pin_mv * s.divider - s.offset_mv;
}

// Each box's facts, one per bsp/<box>.cpp.
const Board &vrx_pro();
const Board &sphere_link();
const Board &pc();
const Board &ascent();
const Board &p1_goggle();

// The box this build is for (KESTREL_BOARD).
const Board &board();

}  // namespace bsp
