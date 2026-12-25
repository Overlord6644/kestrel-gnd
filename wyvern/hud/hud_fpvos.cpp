#include "wyvern/hud/hud_fpvos.hpp"

#include "base/time_util.h"
#include "dvr/dvr.hpp"
#include "hud/osd_detail.hpp"
#include "wyvern/fpvos/fpvos_ui.h"
#include "base/ltrace.hpp"
#include "kestrel_gnd_config.h"
#include "platform/temperature.hpp"
#include "wyvern/latency/air_times.hpp"
#include "wyvern/telemetry/craft_feed.hpp"

#include <algorithm>

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr int kHelloPort = 14571;     // wyvern-gnd: MAVLink there goes on to the camera
// wyvern-gnd's keyframe requests (its commands/keyframe.c, PORT_IDR): a
// 3-character token, "ACK:<token>" back; it passes one at a time to the
// camera and repeats it until the camera answers.
constexpr int kKeyframePort = 11223;
constexpr uint64_t kKeyframeEveryUs = 1000000;   // at most one a second from the menu
constexpr int kTickUs = 16000;        // as pcpilot ticks it
}  // namespace

// What the menu asks of this program (fpvos_ui.h's FUI_CAN_*, said in run()).
// On fpvOS's thread. NULL: not possible.
const char* FpvosLayer::apply(void* ctx, const char* id, int value) {
    auto* self = static_cast<FpvosLayer*>(ctx);
    if (!std::strcmp(id, "record")) {
        // REC's own path, beeps and all: the button thread carries it out.
        self->record_ask_ = value == 0 ? 0 : value == 2 ? 2 : 1;
        std::printf("fpvos: menu asks to %s recording\n", value ? "start" : "stop");
        return value ? "Recording..." : "Stopping...";
    }
    if (!std::strcmp(id, "keyframe")) {
        const uint64_t now = get_time_us();
        if (self->keyframe_at_ && now - self->keyframe_at_ < kKeyframeEveryUs) return "Asked a moment ago";
        self->keyframe_at_ = now;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(kKeyframePort);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        static unsigned n = 0;
        char token[4];
        std::snprintf(token, sizeof(token), "m%02u", n++ % 100);
        if (self->udp_ < 0 || sendto(self->udp_, token, 3, MSG_DONTWAIT, (sockaddr*)&a, sizeof(a)) != 3) return nullptr;
        std::printf("fpvos: keyframe asked (%s)\n", token);
        return "Keyframe asked";
    }
    std::fprintf(stderr, "fpvos: asked for %s = %d, nobody does that yet\n", id, value);
    return nullptr;
}

std::unique_ptr<FpvosLayer> FpvosLayer::start(std::function<void()> changed) {
    const char* assets = std::getenv("KESTREL_FPVOS");
    if (!assets || !*assets) return nullptr;
    std::unique_ptr<FpvosLayer> l(new FpvosLayer);
    l->changed_ = std::move(changed);
    l->assets_ = assets;
    while (l->assets_.size() > 1 && l->assets_.back() == '/') l->assets_.pop_back();
    const char* conf = std::getenv("KESTREL_FPVOS_CONF");
    l->conf_ = conf && *conf ? conf : l->assets_ + ".conf";
    // the ring map's pack: the one map_sync.sh keeps from pcpilot's
    setenv("FUI_MAP_PACK", "/root/maps/swisstopo.mbtiles", 0);
    l->udp_ = socket(AF_INET, SOCK_DGRAM, 0);
    l->thread_ = std::thread([p = l.get()] { p->run(); });
    {
        std::unique_lock<std::mutex> hold(l->lock_);
        l->opened_.wait(hold, [&] { return l->open_result_ != 1; });
        if (l->open_result_) return nullptr;     // the destructor joins the thread
    }
    FpvosLayer* self = l.get();
    telemetry::CraftFeed::instance().tap([self](const uint8_t* p, int n) {
        fui_telemetry(p, n, get_time_us());
    });
    std::printf("fpvos: fpvOS's screens from %s, choices in %s\n", l->assets_.c_str(), l->conf_.c_str());
    return l;
}

FpvosLayer::~FpvosLayer() {
    telemetry::CraftFeed::instance().tap(nullptr);
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (udp_ >= 0) close(udp_);
}

void FpvosLayer::key(kestrel_ui::Key k, bool repeat) {
    std::lock_guard<std::mutex> hold(lock_);
    keys_.emplace_back(k, repeat);
}

void FpvosLayer::video_frame(uint64_t now_us) {
    if (open_result_ == 0) fui_frame(now_us);
}

void FpvosLayer::facts(const Facts& f) {
    std::lock_guard<std::mutex> hold(lock_);
    facts_ = f;
    facts_new_ = true;
}

// fpvOS's own thread: LVGL is used from it alone.
void FpvosLayer::run() {
    auto to_air = [](void* ctx, const uint8_t* frame, int n) {
        auto* self = static_cast<FpvosLayer*>(ctx);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(kHelloPort);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (self->udp_ >= 0)
            (void)!sendto(self->udp_, frame, (size_t)n, MSG_DONTWAIT, (sockaddr*)&a, sizeof(a));
    };
    const int opened = fui_open(assets_.c_str(), conf_.c_str(), apply, to_air, this);
    if (opened) std::fprintf(stderr, "fpvos: %s\n", fui_error());
    {
        std::lock_guard<std::mutex> hold(lock_);
        open_result_ = opened ? -1 : 0;
    }
    opened_.notify_all();
    if (opened) return;
    // DVR > Recording, Record on Arm and VIDEO > Request Keyframe are ours.
    fui_host(FUI_CAN_RECORD | FUI_CAN_KEYFRAME);
    const std::string version = std::string(KESTREL_GND_VERSION) + " (" + KESTREL_GND_GIT_HASH + ")";

    std::vector<std::pair<kestrel_ui::Key, bool>> keys;
    std::string name;
    int vrx_temp_said = INT_MIN + 1;
    while (!stop_) {
        const uint64_t now = get_time_us();
        FuiFacts f{};
        FuiLatency lat{};
        std::string lat_label;
        bool tell = false;
        {
            std::lock_guard<std::mutex> hold(lock_);
            keys.swap(keys_);
            if (facts_new_) {
                name = facts_.recording_name;
                f.mbps = facts_.mbps;
                f.fps = facts_.fps;
                f.width = facts_.width;
                f.height = facts_.height;
                f.signal_a = f.signal_b = -1;
                f.recording = facts_.recording;
                f.recording_name = name.empty() ? nullptr : name.c_str();
                f.version = version.c_str();
                lat.ms = facts_.latency_ms;
                lat.quality = facts_.latency_quality;
                lat_label = facts_.latency_label;
                lat.label = lat_label.c_str();
                lat.peer_ms = facts_.peer_latency_ms;
                lat.peer_quality = facts_.peer_latency_quality;
                lat.peer_fps = facts_.peer_fps;
                facts_new_ = false;
                tell = true;
            }
        }
        if (tell) {
            fui_facts(&f, now);
            fui_latency(&lat, now);
            int t;
            {
                std::lock_guard<std::mutex> hold(lock_);
                t = facts_.vrx_temp_c;
            }
            if (t != vrx_temp_said) {
                vrx_temp_said = t;
                fui_info("vrx_temp", t == INT_MIN ? "" : std::to_string(t).c_str());
            }
        }
        for (const auto& k : keys)
            if (k.first <= kestrel_ui::Key::Back) fui_key((FuiKey)k.first, k.second);
        keys.clear();
        if (fui_draw(now)) {
            {
                std::lock_guard<std::mutex> hold(lock_);
                const uint32_t* p = fui_pixels();
                picture_.assign(p, p + (size_t)FUI_W * FUI_H);
                fresh_ = true;
            }
            if (changed_) changed_();
        }
        menu_open_ = fui_menu_open() != 0;
        const uint64_t spent = get_time_us() - now;
        if (spent < kTickUs) usleep((useconds_t)(kTickUs - spent));
    }
    fui_close();
}

void FpvosLayer::draw(render::Canvas& canvas, const float* mvp, float fw, float fh) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (fresh_) {
            if (image_) canvas.update_image(image_, FUI_W, FUI_H, picture_.data());
            else image_ = canvas.make_image(FUI_W, FUI_H, picture_.data());
            fresh_ = false;
        }
    }
    if (!image_) return;
    const float v[] = {
        -fw, -fh, 0.0f, 0.0f, 1.0f,
         fw, -fh, 0.0f, 1.0f, 1.0f,
        -fw,  fh, 0.0f, 0.0f, 0.0f,
         fw,  fh, 0.0f, 1.0f, 0.0f,
    };
    canvas.set_transform(mvp);
    canvas.image_quad(image_, v, 1.0f, 1.0f, 1.0f, 1.0f);
}

// ---- in the HUD's loop ------------------------------------------------------------

// The frame as fpvOS has it: what the video is, then its picture over it. The
// idle screen, the panels, the instruments and the menu are all in that
// picture; only the prompts of this program (a card to format...) go on top.
// The goggles row's latency. This VRX's own: capture to the picture lit on
// its output, the median of the last second (a picture's figure is its
// slowest slice's), from the renderer's ring - with the camera's capture
// times from wyvern-gnd's relay on a Sphere Link. But when the PC that shows
// this VRX's output (its HDMI through a capture card, or the VRX as a
// webcam) says what it measures, that is the figure: it ends where the
// pilot looks. Ours goes to the PC once a second (wyvern/latency/air_times).
namespace {
struct OwnLatency {
    uint64_t at = 0, said_at = 0;
    uint32_t seq = 0;
    float median = -1, p95 = -1;
    int n = 0;
};
}  // namespace

static void latency_figure(LatencyRing& ring, pthread_mutex_t& lock, FpvosLayer::Facts& facts) {
    static OwnLatency own;
    const uint64_t now = get_time_us();
    if (now - own.at >= 250000) {
        own.at = now;
        static std::vector<LatencyFrame> v;
        pthread_mutex_lock(&lock);
        ring.copy_to(v, 240);
        pthread_mutex_unlock(&lock);
        std::vector<float> ms;
        int no_air = 0, old = 0;
        for (const auto& e : v) {
            if (!e.air) no_air++;
            else if (!e.t_us || e.t_us + 1000000 < now) old++;
            if (!e.air || !e.t_us || e.t_us + 1000000 < now) continue;
            float t = e.processing_ms + e.net_ms + e.dec_ms + e.disp_ms;
            if (e.nslices >= 1) t = *std::max_element(e.slice_ms, e.slice_ms + e.nslices);
            if (t > 0) ms.push_back(t);
        }
        own.n = (int)ms.size();
        static uint64_t told = 0;
        if (now - told >= 5000000) {   // the figure's inputs, in the log every 5 s
            told = now;
            printf("fpvos: latency from %zu of the ring's last %zu (no air part %d, older than 1 s %d)\n",
                   ms.size(), v.size(), no_air, old);
        }
        own.median = own.p95 = -1;
        if (!ms.empty()) {
            std::sort(ms.begin(), ms.end());
            // From the light, not the capture: row 0's light is on average
            // half the shutter older than its capture (the camera's own).
            const float exp_half_ms = wyvern::AirTimes::instance().exposure_us(ltrace::now_us()) / 2000.0f;
            own.median = ms[ms.size() / 2] + exp_half_ms;
            own.p95 = ms[std::min(ms.size() - 1, ms.size() * 95 / 100)] + exp_half_ms;
        }
    }
    auto& air = wyvern::AirTimes::instance();
    if (now - own.said_at >= 1000000) {
        own.said_at = now;
        sc_report r{};
        r.source = SC_SRC_VRX;
        r.kind = SC_C2A;
        r.quality = own.n ? SC_Q_GOOD : SC_Q_NONE;
        r.median_us = own.n ? (uint32_t)(own.median * 1000) : 0;
        r.p95_us = own.n ? (uint32_t)(own.p95 * 1000) : 0;
        r.frames = (uint16_t)std::min(own.n, 65535);
        r.seq = ++own.seq;
        air.report(r);
    }
    // A PC's own figure (air.peer) is not drawn here: this OSD is the HDMI's
    // and the webcam's alike, and the PC says its own in its window's title
    // (pcpilot's latency.c). fpvos_ui still takes one (FuiLatency.peer_ms).
    // The screen's own lag (KESTREL_PANEL_MS, calibrated from photos of a
    // timer) is added to what this OSD shows, not to the REPORT: a capture
    // card that takes this HDMI does not see this screen's panel.
    static const float panel_ms = [] {
        const char* e = std::getenv("KESTREL_PANEL_MS");
        const float v = e && *e ? (float)std::atof(e) : 0.0f;
        return v > 0 && v < 100 ? v : 0.0f;
    }();
    facts.latency_ms = own.median >= 0 ? own.median + panel_ms : own.median;
    facts.latency_quality = own.n ? 2 : 0;
}

void OSD::render_fpvos(Frame& f) {
    FpvosLayer::Facts facts;
    latency_figure(osd_vars.latency_ring, osd_mutex, facts);
    facts.mbps = f.v_bw;
    facts.fps = f.cur_fps;
    facts.width = (int)f.v_width;
    facts.height = (int)f.v_height;
    DvrRecorder& r = DvrRecorder::instance();
    facts.recording = r.is_recording();
    if (facts.recording) facts.recording_name = r.current_file();
    // The menu's INFO > VRX Temp: this unit's SoC, as the HUD's strip reads
    // it (which is not drawn under fpvOS); the reader keeps to once a second.
    {
        static platform::TemperatureReader temperature(bsp::board());
        const int md = temperature.millidegrees(get_time_ms());
        if (md != platform::TemperatureReader::none) facts.vrx_temp_c = (md + 500) / 1000;
    }
    fpvos_->facts(facts);
    fpvos_->draw(*canvas_, f.mvp_c, f.frustum_w, f.frustum_h);
}
