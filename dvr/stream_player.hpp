#pragma once
#include <map>
#include "dvr_library.hpp"
#include "telemetry_track.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
namespace dvr {
class StreamPlayer {
public:
    struct Output {
        std::function<void(bool)> select;
        std::function<bool()> ready,failed;
        std::function<void(const std::vector<uint8_t>&,uint64_t,uint8_t,bool)> feed;
        std::function<void(bool)> pause;
        std::function<void(const std::string&)> started;
        std::function<void(uint64_t)> seek; // reset decoder; suppress frames before this PTS
        std::function<uint64_t()> decoded; // last completed PTS + 1, zero after reset
    };
    struct State {
        bool busy=false,playing=false,paused=false,seeking=false,deleting=false;
        uint64_t deletion_revision=0;
        std::string deletion_message;
        std::string file,error,telemetry_error;
        bool overlay=false;   // the clip's HUD is its overlay track (take_overlay), not a sidecar
        uint64_t started_us=0;
        uint64_t position_us=0,duration_us=0,revision=0,seek_target_us=0;
        uint64_t present_from_us=0; // exact seek frame; older scanout cannot supply playback HUD
        std::vector<dvr_lib::Recording> recordings;
        std::vector<double> durations;   // each recording's seconds (0: not known), as recordings
    };
    StreamPlayer(std::string directory,Output output,int width=1920,int height=1080);
    ~StreamPlayer();
    void play(const std::string& name);
    void stop();
    void pause();
    // Snap the requested time to a keyframe in the requested direction.
    void seek_relative(int seconds,uint64_t presented_us);
    void erase(const std::string& name);
    // Lists the folder again (State::recordings) - when the gallery or the
    // menu opens, or a recording starts or ends. Played and deleted clips
    // list it on their own; nothing else does, so an idle card is not read.
    void refresh();
    State state() const;
    std::shared_ptr<const media::TelemetrySample> telemetry_at(uint64_t position_us) const;
    size_t telemetry_held() const;   // the playing clip's HUD samples kept (none once it ends)
    // The overlay track's samples (State::overlay) up to position_us - the
    // picture on the screen - in order, into out. generation changes when the
    // clip or a seek starts the track again (its next sample a sync sample):
    // the caller's layers go first.
    void take_overlay(uint64_t position_us,std::vector<std::vector<uint8_t>>& out,uint64_t& generation);
private:
    void run();
    void play_file(const std::string&,uint64_t generation);
    std::string directory_;Output output_;int width_,height_;
    mutable std::mutex mutex_;std::condition_variable wake_;
    State state_;std::string requested_,delete_requested_;
    std::atomic<bool> quit_{false},paused_{false};
    bool refresh_=true;   // under mutex_: list the folder at the next wake
    std::atomic<uint64_t> generation_{0};
    std::atomic<uint64_t> seek_revision_{0};
    struct PresentedSample {uint64_t us;std::shared_ptr<const media::TimedTelemetry> data;};
    std::deque<PresentedSample> telemetry_samples_;
    struct OverlaySample {uint64_t us;std::vector<uint8_t> bytes;};
    std::deque<OverlaySample> overlay_samples_;   // read ahead with the pictures
    uint64_t overlay_generation_=0;
    std::vector<uint64_t> keyframes_us_;
    // Recordings' lengths, by name and size (a file still being written is
    // read again as it grows): the worker's only, so a listing reads each once.
    std::map<std::pair<std::string,uint64_t>,double> durations_;
    std::thread worker_;
};
}
