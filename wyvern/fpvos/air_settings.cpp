#include "wyvern/fpvos/air_settings.hpp"
extern "C" {
#include "wyvern/telemetry/messages.h"
}
#include "system/air/encoder.hpp"

#include <cmath>
#include <cstring>

using kestrel_ui::ReceiverControl;

void AirSettings::frame(const struct mav_frame& f) {
    if (!f.checked || f.id != MSG_PARAM_VALUE || f.comp != MAV_COMP_CAMERA_UNIT) return;
    const char* name = (const char*)f.pay + 8;
    have_[std::string(name, strnlen(name, 16))] = mav_f(f.pay);
}

void AirSettings::out(uint32_t id, const mav_pay& p) {
    uint8_t b[MAV_FRAME_MAX];
    if (send) send(b, mav_frame(b, seq_++, 255, 190, id, &p));
}

void AirSettings::set(const char* name, float v) {
    mav_pay p{};
    pay_f(&p, v);
    pay_u8(&p, 1);
    pay_u8(&p, MAV_COMP_CAMERA_UNIT);
    pay_text(&p, name, 16);
    pay_u8(&p, 9);
    out(MSG_PARAM_SET, p);
}

void AirSettings::update(kestrel_ui::BackendState& b, bool present, uint64_t now) {
    if (!present) {                       // another camera may come back
        have_.clear();
        asked_ = 0;
    } else if (have_.size() < 8 && (!asked_ || now - asked_ > 2000000)) {
        mav_pay p{};
        asked_ = now;
        pay_u8(&p, 1);
        pay_u8(&p, MAV_COMP_CAMERA_UNIT);
        out(MSG_PARAM_REQUEST_LIST, p);
    }
    auto row = [&](const char* id, bool known) -> ReceiverControl& {
        ReceiverControl& c = b.controls[id];
        c = {};
        c.known = c.enabled = known;
        c.reason = !present ? "Connect an air unit." : known ? "" : "Waiting for the air unit's settings.";
        return c;
    };
    const auto exposure = have_.find("EXP_MAX"), mirror = have_.find("VID_MIRROR"), flip = have_.find("VID_FLIP");

    ReceiverControl& e = row("Max Exposure", exposure != have_.end());
    if (e.known) {
        e.value = (int)std::lround(exposure->second);
        for (int i = 0; i < air::kArMaxExpCount; i++)
            e.choices.push_back({air::kArMaxExpVals[i], air::kArMaxExpLabels[i]});
        bool listed = false;
        for (const auto& c : e.choices) listed |= c.value == e.value;
        if (!listed) {
            char t[24];
            std::snprintf(t, sizeof(t), "%.1f ms", e.value / 1000.0);
            e.choices.insert(e.choices.begin(), {e.value, t});
        }
    }
    ReceiverControl& r = row("Rotate", mirror != have_.end() && flip != have_.end());
    if (r.known) {
        r.value = flip->second > 0.5f;
        r.choices = {{0, "0"}, {1, "180"}};
        if ((mirror->second > 0.5f) != (flip->second > 0.5f)) {
            r.enabled = false;
            r.text = "MIRRORED";
            r.reason = "This camera's picture is mirrored, which this row cannot show.";
        }
    }
    const auto ai = have_.find("AI_ON");
    ReceiverControl& a = row(kAi, ai != have_.end());
    if (a.known) {
        a.value = ai->second > 0.5f;
        a.choices = {{0, "OFF"}, {1, "ON"}};
    }
    for (const char* id : {"Video Mode", "EV", "White Balance", "Saturation", "Contrast", "Sharpness", "3D DNR", "Focus Mode"})
        row(id, false).reason = present ? "Not from this menu yet. On a PC, pcpilot's camera menu (key o) has it." : "Connect an air unit.";
    // aalink sets it all the time: a value from here would not last.
    row("Max Bitrate", false).reason = present ? "The link sets the bitrate by itself." : "Connect an air unit.";
}

std::string AirSettings::apply(const std::string& id, int value) {
    if (id == "Max Exposure") {
        set("EXP_MAX", (float)value);
    } else if (id == kAi) {
        set("AI_ON", value ? 1.0f : 0.0f);
    } else {
        set("VID_MIRROR", (float)value);
        set("VID_FLIP", (float)value);
    }
    return "Sent to the air unit";
}
