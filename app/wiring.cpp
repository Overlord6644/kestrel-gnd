#include "app/wiring.hpp"

#include "dvr/dvr_sink.hpp"
#include "dvr/dvr.hpp"
#include "hud/osd.hpp"
#include "motion/imu_reader.hpp"
#include "radio/ar8030_link.hpp"
#include "radio/model.hpp"
#include "kestrel_gnd_features.h"
#if KESTREL_BOARD_SPHERELINK
#include <cstdlib>
#include "radio/rtp_link.hpp"
#include "telemetry/craft_feed.hpp"
#endif

void run_radio(radio::Model& model, const Ar8030Config& cfg, Settings& settings,
               const VideoCodec& codec, std::shared_ptr<Vdec> vdec,
               std::shared_ptr<OSD> osd, std::atomic<bool>* stop, int slot, int port,
               radio::StripVideo::MakeDecoder strip_decoder,
               std::function<std::unique_ptr<hal::StripJoiner>()> strip_joiner) {
#if KESTREL_BOARD_SPHERELINK
    // Its radio is the system's (APFPV or WFB-ng): the video comes as RTP.
    const char* p = getenv("KESTREL_RTP_PORT");
    const char* t = getenv("KESTREL_TELEMETRY_PORT");
    telemetry::CraftFeed::instance().start(t ? atoi(t) : 14570, [osd] { if (osd) osd->signal_render(); });
    radio::RtpLink rtp(model, codec, vdec, stop, p ? atoi(p) : 5600);
    DvrSink rtp_sink(codec, DvrRecorder::instance(), [osd] { return osd && osd->is_dvr_screen_enabled(); });
    rtp.add_video_sink(&rtp_sink);
    rtp.run();
    telemetry::CraftFeed::instance().stop();
    return;
#else
    // The radio: the AR8030, reporting to its model, writing its streams.
    auto link = std::make_shared<Ar8030Link>(model, cfg, settings, codec, vdec, stop, "127.0.0.1", 50000,
                                             slot, port);
    if (strip_decoder && strip_joiner) link->set_strips(std::move(strip_decoder), std::move(strip_joiner));
    // What reads it besides the HUD (which watched its parts when it was
    // made): the air unit's IMU samples, and the recording, a video sink -
    // each on a thread of its own.
    auto imu = std::make_unique<motion::ImuReader>(model.imu());
    DvrSink dvr_sink(codec, DvrRecorder::instance(), [osd] { return osd && osd->is_dvr_screen_enabled(); });
    link->add_video_sink(&dvr_sink);
    link->run();
    // Stopped: its threads joined (the destructor), then its readers here let go.
    link.reset();
    imu.reset();
#endif
}
