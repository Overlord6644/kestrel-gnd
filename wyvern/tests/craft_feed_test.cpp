// The telemetry feed: what the panels get from MAVLink frames, and that old
// values and a silent link leave them as they were.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "wyvern/telemetry/craft_feed.hpp"
#include "wyvern/telemetry/messages.h"
#include "base/time_util.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void send(uint8_t comp, uint32_t id, const mav_pay& p) {
    static uint8_t seq;
    uint8_t f[MAV_FRAME_MAX];
    telemetry::CraftFeed::instance().feed(f, mav_frame(f, seq++, 1, comp, id, &p));
}

int main() {
    auto& feed = telemetry::CraftFeed::instance();
    const uint64_t now = get_time_us();

    BfTelem t;
    t.have_pack_v = true;
    t.pack_v = 15.0f;
    t.osd_src = BfTelem::kElPackV | BfTelem::kElSpeed;
    telemetry::into_flight(feed.get(), now, t);      // nothing heard: untouched
    CHECK(t.pack_v == 15.0f && t.arm == -1 && !t.have_speed && t.osd_src == (BfTelem::kElPackV | BfTelem::kElSpeed));

    mav_pay p{};
    pay_u32(&p, 0); pay_u8(&p, 2); pay_u8(&p, 0); pay_u8(&p, 129); pay_u8(&p, 4); pay_u8(&p, 3);
    send(1, MSG_HEARTBEAT, p); p.n = 0;
    pay_u32(&p, 0); pay_u32(&p, 0); pay_u16(&p, 0);
    for (int i = 0; i < 10; i++) pay_u16(&p, i < 6 ? 3800 : 0xffff);
    pay_u16(&p, 1000); pay_u32(&p, 0);
    send(1, MSG_BATTERY_STATUS, p); p.n = 0;
    pay_u32(&p, 0); pay_u32(&p, 0); pay_u32(&p, 0); pay_u16(&p, 0); pay_u16(&p, 22800); pay_u16(&p, 1250);
    for (int i = 0; i < 6; i++) pay_u16(&p, 0);
    pay_u8(&p, 55);
    send(1, MSG_SYS_STATUS, p); p.n = 0;
    pay_f(&p, 0); pay_f(&p, 10); pay_f(&p, 0); pay_f(&p, 1.5f); pay_u16(&p, 0); pay_u16(&p, 0);
    send(1, MSG_VFR_HUD, p); p.n = 0;
    pay_u32(&p, 0); pay_u16(&p, 100); pay_u8(&p, 0); pay_u8(&p, 0); pay_text(&p, "AUTOTUNE123", 16); pay_text(&p, "", 60);
    send(191, MSG_WYVERN_CRAFT, p);

    telemetry::into_flight(feed.get(), get_time_us(), t);
    CHECK(t.arm == 1 && std::fabs(t.pack_v - 22.8f) < 0.01f && std::fabs(t.cell_v - 3.8f) < 0.01f);
    CHECK(t.have_amps && std::fabs(t.amps - 12.5f) < 0.01f && t.batt_pct == 55);
    CHECK(t.have_speed && std::fabs(t.speed_kmh - 36.0f) < 0.01f && t.osd_src == 0);
    CHECK(!strcmp(t.mode, "AUTOTUN") && t.stamp_us >= now);

    BfTelem later;
    telemetry::into_flight(feed.get(), get_time_us() + 3000000, later);
    CHECK(later.arm == -1 && !later.have_pack_v && !later.have_speed && later.stamp_us == 0);

    printf(fails ? "craft_feed: %d failed\n" : "craft_feed: ok\n", fails);
    return fails != 0;
}
