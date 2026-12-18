#pragma once
#include "ui/controller.hpp"
#include "ui_lvgl/hud_protocol.hpp"
#include "system/recorded_telemetry.hpp"
#include "motion/imu_stream.hpp"
#include "ui/recorded_readings.hpp"
namespace app {
inline std::shared_ptr<const media::TelemetrySample> record_hud(const kestrel_ui::Controller& controller,
        const kestrel_ui::Model& m,uint64_t now) {
    auto s=std::make_shared<media::TelemetrySample>();auto& v=s->values;auto& text=s->text;
    const auto& b=m.backend;
    kestrel_ui::record_readings(b,now,*s);   // flight.*, vrx.*, link.*, video.*, fc/vtx text: both receivers'
    // The AR9311's own: its HUD's motion, the link warning, the BF OSD canvas
    // (the playback HUD's, from the sidecar: TODO(overlay track) - its pixels
    // replace these).
    v["motion.dx"]=b.hud_dx;v["motion.dy"]=b.hud_dy;v["motion.bank_rad"]=b.hud_bank;v["motion.reactivity"]=m.dynamic;
    v["link.warning"]=controller.link_warning();s->grid=b.bf_grid;
    text["clock"]=m.clock_text(std::time(nullptr),now);
    auto& imu=motion::ImuStream::get();double rate[3]{};const bool rates=imu.recent_rate_dps(20000,rate);
    v["imu.rate_valid"]=rates;
    if(rates){v["imu.x_dps"]=rate[0];v["imu.y_dps"]=rate[1];v["imu.z_dps"]=rate[2];}
    const auto status=imu.status();motion::Quat q;
    const bool orientation=status.live && imu.orientation_at(status.newest_us,&q);v["imu.orientation_valid"]=orientation;
    if(orientation){v["imu.qw"]=q.w;v["imu.qx"]=q.x;v["imu.qy"]=q.y;v["imu.qz"]=q.z;}
    s->hud=kestrel_ui::hud_ipc::encode(controller.hud_data(now,true));return s;
}
inline double reading(const media::TelemetrySample& s,const char* key,double fallback=0) {
    const auto i=s.values.find(key);return i==s.values.end()?fallback:i->second;
}
}
