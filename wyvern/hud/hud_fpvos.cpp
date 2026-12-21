#include "wyvern/hud/hud_fpvos.hpp"

#include "base/time_util.h"
#include "dvr/dvr.hpp"
#include "hud/osd_detail.hpp"
#include "wyvern/fpvos/fpvos_ui.h"
#include "wyvern/telemetry/craft_feed.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr int kHelloPort = 14571;     // wyvern-gnd: MAVLink there goes on to the camera
constexpr int kTickUs = 16000;        // as pcpilot ticks it

const char* nobody_does(void*, const char* id, int value) {
    std::fprintf(stderr, "fpvos: asked for %s = %d, nobody does that yet\n", id, value);
    return nullptr;
}
}  // namespace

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
    const int opened = fui_open(assets_.c_str(), conf_.c_str(), nobody_does, to_air, this);
    if (opened) std::fprintf(stderr, "fpvos: %s\n", fui_error());
    {
        std::lock_guard<std::mutex> hold(lock_);
        open_result_ = opened ? -1 : 0;
    }
    opened_.notify_all();
    if (opened) return;

    std::vector<std::pair<kestrel_ui::Key, bool>> keys;
    std::string name;
    while (!stop_) {
        const uint64_t now = get_time_us();
        FuiFacts f{};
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
                facts_new_ = false;
                tell = true;
            }
        }
        if (tell) fui_facts(&f, now);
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
void OSD::render_fpvos(Frame& f) {
    FpvosLayer::Facts facts;
    facts.mbps = f.v_bw;
    facts.fps = f.cur_fps;
    facts.width = (int)f.v_width;
    facts.height = (int)f.v_height;
    DvrRecorder& r = DvrRecorder::instance();
    facts.recording = r.is_recording();
    if (facts.recording) facts.recording_name = r.current_file();
    fpvos_->facts(facts);
    fpvos_->draw(*canvas_, f.mvp_c, f.frustum_w, f.frustum_h);
}
