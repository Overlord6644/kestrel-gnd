#include "wyvern/fpvos/air_settings.hpp"
extern "C" {
#include "wyvern/telemetry/messages.h"
}
#include "system/air/encoder.hpp"

#include <cmath>
#include <cstring>

using kestrel_ui::ReceiverControl;

void AirSettings::frame(const struct mav_frame& f) {
    if (!f.checked || f.id != MSG_PARAM_VALUE || (f.comp != MAV_COMP_CAMERA_UNIT && f.comp != MAV_COMP_VRX)) return;
    const char* name = (const char*)f.pay + 8;
    if (f.comp == MAV_COMP_VRX) ground_said_ = true;
    (f.comp == MAV_COMP_VRX ? ground_ : have_)[std::string(name, strnlen(name, 16))] = mav_f(f.pay);
}

void AirSettings::out(uint32_t id, const mav_pay& p) {
    uint8_t b[MAV_FRAME_MAX];
    if (send) send(b, mav_frame(b, seq_++, 255, 190, id, &p));
}

void AirSettings::set(const char* name, float v, uint8_t to) {
    mav_pay p{};
    pay_f(&p, v);
    pay_u8(&p, 1);
    pay_u8(&p, to);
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
    // The link's channel: the ground unit says every 2 s which it is on and
    // which it may take, or nothing (another link, an older one): no row then.
    if (ground_said_) { ground_said_ = false; ground_at_ = now; }
    if (ground_at_ && now - ground_at_ > 6000000) { ground_.clear(); ground_at_ = 0; }
    if (ground_.count("LNK_CHAN") && ground_.count("LNK_CH1")) {
        ReceiverControl& c = row(kChannel, true);
        c.value = (int)ground_["LNK_CHAN"];
        for (const auto& [name, v] : ground_)
            if (name != "LNK_CHAN") c.choices.push_back({(int)v, std::to_string((int)v)});
        c.enabled = present;     // both ends move together: not without the camera
        if (!present) c.reason = "Connect an air unit.";
    }
    for (const char* id : {"Video Mode", "EV", "White Balance", "Saturation", "Contrast", "Sharpness", "3D DNR", "Focus Mode"})
        row(id, false).reason = present ? "Not from this menu yet. On a PC, pcpilot's camera menu (key o) has it." : "Connect an air unit.";
    // aalink sets it all the time: a value from here would not last.
    row("Max Bitrate", false).reason = present ? "The link sets the bitrate by itself." : "Connect an air unit.";
}

std::string AirSettings::apply(const std::string& id, int value) {
    if (id == "Max Exposure") {
        set("EXP_MAX", (float)value, MAV_COMP_CAMERA_UNIT);
    } else if (id == kAi) {
        set("AI_ON", value ? 1.0f : 0.0f, MAV_COMP_CAMERA_UNIT);
    } else if (id == kChannel) {
        set("LNK_CHAN", (float)value, MAV_COMP_VRX);
        return "Changing channel";
    } else {
        set("VID_MIRROR", (float)value, MAV_COMP_CAMERA_UNIT);
        set("VID_FLIP", (float)value, MAV_COMP_CAMERA_UNIT);
    }
    return "Sent to the air unit";
}
