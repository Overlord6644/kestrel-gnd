#pragma once
// fpvOS on the VRX: the very screens pcpilot shows (wyvern/fpvos/fpvos_ui.h), drawn
// on a thread of their own to a 1920x1080 picture that the HUD's loop lays
// over the video plane in place of its own HUD and menu. One source, so the
// VRX and pcpilot always show the same.
//
// On when KESTREL_FPVOS names the folder of fpvOS's pictures and fonts (the
// one pcpilot has as assets/fpvos). The menu's choices are kept in
// KESTREL_FPVOS_CONF, else beside that folder as fpvos.conf.
#include "render/canvas.hpp"
#include "ui/model.hpp"

#include <atomic>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FpvosLayer {
public:
    // What the program knows besides the telemetry (fpvos_ui.h's FuiFacts).
    struct Facts {
        double mbps = 0;
        int fps = 0, width = 0, height = 0;
        bool recording = false;
        std::string recording_name;
        // the goggles row's latency (fpvos_ui.h's FuiLatency)
        float latency_ms = -1;
        int latency_quality = 0;
        std::string latency_label;          // the peer's name ("PC")
        float peer_latency_ms = -1;         // the PC's, that shows this output
        int peer_latency_quality = 0;
        int peer_fps = 0;                   // the pictures a second it shows
        int vrx_temp_c = INT_MIN;           // this receiver's SoC (the menu's INFO); INT_MIN: not read
    };

    // nullptr when it is not asked for, or cannot start (said on stderr).
    // changed(): called from its thread when a new picture is ready.
    static std::unique_ptr<FpvosLayer> start(std::function<void()> changed);
    ~FpvosLayer();
    FpvosLayer(const FpvosLayer&) = delete;
    FpvosLayer& operator=(const FpvosLayer&) = delete;

    // From any thread.
    void key(kestrel_ui::Key k, bool repeat);
    void video_frame(uint64_t now_us);
    void facts(const Facts& f);
    bool menu_open() const { return menu_open_.load(std::memory_order_relaxed); }
    // A recording the menu asked for (DVR > Recording, Record on Arm), taken
    // once by the thread that drives the recorder as REC does (app/input.cpp,
    // through OSD::take_rec_on_arm): -1 none, 0 stop, 1 start, 2 start with
    // no failure tone (Record on Arm asking again).
    int take_record() { return record_ask_.exchange(-1); }

    // On the thread that draws, inside a frame: the newest picture over the
    // whole screen. mvp and the half extents as the HUD's centre frame has them.
    void draw(render::Canvas& canvas, const float* mvp, float frustum_w, float frustum_h);

private:
    FpvosLayer() = default;
    void run();
    static const char* apply(void* ctx, const char* id, int value);   // the menu's asks (fpvos_ui.h FuiApply)

    std::function<void()> changed_;
    std::thread thread_;
    std::atomic<bool> stop_{false}, menu_open_{false};
    std::mutex lock_;
    std::condition_variable opened_;
    std::atomic<int> open_result_{1};           // 1: not yet; 0 ready; -1 failed
    std::string assets_, conf_;
    std::vector<std::pair<kestrel_ui::Key, bool>> keys_;
    Facts facts_;
    bool facts_new_ = false;
    std::vector<uint32_t> picture_;             // the newest, for the drawing thread
    bool fresh_ = false;
    render::ImageId image_ = 0;
    int udp_ = -1;                              // to wyvern-gnd: frames for the camera, keyframe asks
    std::atomic<int> record_ask_{-1};           // take_record()'s
    uint64_t keyframe_at_ = 0;                  // the last keyframe asked for (fpvOS's thread)
};
