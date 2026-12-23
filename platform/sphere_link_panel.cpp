// The Eachine Sphere Link's buttons (RK3566, Radxa Zero 3): plain GPIO lines on
// the gpio3 bank, not on the kernel input layer and not a resistor ladder.
// Read here through the GPIO character device, 50 times a second, through the
// same debouncing as every other box (panel_logic.hpp): a press counts once it
// has held 40 ms, the arrows repeat after 450 ms every 140 ms.
//
// The lines and their polarity are the ones PixelPilot's map for this box
// reads (sbc-groundstations, board/eachine/sphere-link/overlay/etc/
// pixelpilot.yaml): every button reads 1 while pressed, 0 at rest, plain
// inputs with no bias. The header pins are the device tree's gpio-line-names.
//
//   button        gpio3 line  header   kestrel
//   up                 9      PIN_16   Up
//   down              10      PIN_18   Down
//   left               2      -        Left
//   right              5      PIN_40   Right
//   center             1      PIN_11   Ok (opens the menu from the live view)
//   REC               18      -        Rec
//   AP                 6      PIN_38   Back (the box has no back key; kestrel
//                                       has no hotspot to toggle here)
//
// REC is refused while the DVR partition is exported to the PC as a USB disk
// (the gadget's mass storage has a file): recording on the VRX then would
// corrupt it, as the VRX's rec-toggle.sh already says for PixelPilot.
#include "platform/native_panel.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <glob.h>
#include <linux/gpio.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace platform {
namespace {

struct Line {
    unsigned offset;
    PanelKey key;
};
// In priority order: the first held one wins when the debouncer is given one
// key (two at once count as none, panel_logic.hpp).
const Line kLines[] = {
    {9, PanelKey::Up},    {10, PanelKey::Down}, {2, PanelKey::Left}, {5, PanelKey::Right},
    {1, PanelKey::Ok},    {18, PanelKey::Rec},  {6, PanelKey::Back},
};
constexpr unsigned kCount = sizeof(kLines) / sizeof(kLines[0]);
const char* kBank = "gpio3";   // the chip's label (/dev/gpiochip3 on this box)
const char* kStorageFile = "/sys/kernel/config/usb_gadget/g1/functions/mass_storage.usb0/lun.0/file";

// The chip whose label is kBank, -1 if there is none.
int open_bank(std::string& path) {
    glob_t g{};
    int fd = -1;
    if (glob("/dev/gpiochip*", 0, nullptr, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc && fd < 0; i++) {
            const int c = open(g.gl_pathv[i], O_RDONLY | O_CLOEXEC);
            if (c < 0) continue;
            gpiochip_info info{};
            if (ioctl(c, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 && std::strcmp(info.label, kBank) == 0) {
                fd = c;
                path = g.gl_pathv[i];
            } else {
                close(c);
            }
        }
    }
    globfree(&g);
    return fd;
}

bool storage_exported() {
    std::ifstream f(kStorageFile);
    std::string s;
    std::getline(f, s);
    return !s.empty();
}

class SphereLinkPanel final : public NativePanel {
    int lines_ = -1;   // one handle for all the buttons
    std::string chip_;
    PanelDebouncer keys_;

  public:
    SphereLinkPanel() {
        const int chip = open_bank(chip_);
        if (chip >= 0) {
            gpiohandle_request req{};
            for (unsigned i = 0; i < kCount; i++) req.lineoffsets[i] = kLines[i].offset;
            req.lines = kCount;
            req.flags = GPIOHANDLE_REQUEST_INPUT;
            std::snprintf(req.consumer_label, sizeof(req.consumer_label), "kestrel-panel");
            if (ioctl(chip, GPIO_GET_LINEHANDLE_IOCTL, &req) == 0) lines_ = req.fd;
            else std::perror("panel: gpio3 lines (held by another program?)");
            close(chip);
        }
        std::printf("panel: Sphere Link buttons %s%s\n", lines_ >= 0 ? "on " : "unavailable",
                    lines_ >= 0 ? chip_.c_str() : "");
    }
    ~SphereLinkPanel() override {
        if (lines_ >= 0) close(lines_);
    }
    std::vector<PanelEvent> take() override {
        if (lines_ < 0) return {};
        const uint64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        gpiohandle_data data{};
        const bool valid = ioctl(lines_, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &data) == 0;
        PanelKey raw = PanelKey::None;
        unsigned held = 0;
        for (unsigned i = 0; valid && i < kCount; i++)
            if (data.values[i]) {
                if (!held) raw = kLines[i].key;
                held++;
            }
        if (held > 1) raw = PanelKey::None;   // two at once: none, until a release
        std::vector<PanelEvent> out;
        if (auto e = keys_.sample(raw, valid, now)) {
            if (e->key == PanelKey::Rec && storage_exported()) {
                std::printf("panel: REC refused - the DVR is a USB disk on the PC (record there)\n");
                std::fflush(stdout);
            } else {
                out.push_back(*e);
            }
        }
        return out;
    }
    void beep(PanelTone) override {}   // no beeper on this box
    std::string sources() const override { return lines_ >= 0 ? ", Sphere Link buttons (GPIO)" : ""; }
};

}  // namespace

std::unique_ptr<NativePanel> make_native_panel() { return std::make_unique<SphereLinkPanel>(); }

}  // namespace platform
