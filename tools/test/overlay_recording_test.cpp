// app/overlay_recording.hpp: the HUD overlay track's encoder follows the
// recorder (REC on, a new file, REC off) the same way on both receivers, and
// its samples reach the recorder's inbox on the overlay track, a sync first.
#include "app/overlay_recording.hpp"

#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

// An engine as the View and the OSD are to the recorder: takes an encoder,
// draws its layers into it a frame at a time.
struct Engine {
    overlay::Encoder* enc = nullptr;
    int sets = 0;
    void set_overlay(overlay::Encoder* e) { enc = e; sets++; }
    void frame(uint32_t colour) {
        if (!enc || !enc->started()) return;
        const bool sync = enc->begin(dvr::rec_now_us());
        std::vector<uint32_t> px(32 * 16, colour);
        if (sync) enc->define(0, 1, 100, 200, 32, 16);
        enc->image(0, 0, 0, 32, 16, px.data(), 32);
        enc->end();
    }
};

std::vector<dvr::RecInbox::Sample> taken(dvr::RecInbox& in) {
    dvr::RecInbox::Taken t;
    in.take(t);
    return t.samples;
}
}  // namespace

int main() {
    dvr::RecInbox inbox;
    Engine engine;
    overlay::Encoder::Options opt;
    opt.threaded = false;   // deflated in end(): the samples are there at once
    app::OverlayRecording<Engine> rec(inbox, engine, opt);
    const auto tracks = inbox.tracks();
    check(tracks.size() == 1 && tracks[0].entry == "mett" && tracks[0].mime == dvr::rec::kOverlayMime,
          "the overlay track registered once, before REC");

    rec.tick();
    check(!engine.enc, "not recording: no encoder");

    inbox.set_recording(true);   // as the recorder does it: REC first, then the file
    rec.tick();
    check(!engine.enc, "REC before its file is open: no encoder yet");
    inbox.file_opened();
    rec.tick();
    check(engine.enc && engine.sets == 1, "REC: the engine has an encoder once the file is open");
    overlay::Encoder* first = engine.enc;
    engine.frame(0xff102030);
    engine.frame(0xff405060);
    auto s = taken(inbox);
    check(s.size() == 2 && s[0].handle == 0 && s[0].sync && !s[1].sync, "two frames: a sync sample, then a change");
    check(s.size() == 2 && s[0].mono_us <= s[1].mono_us && s[0].mono_us > 0, "on the recording's monotonic clock");

    rec.tick();
    check(engine.enc == first && engine.sets == 1, "the same file: the same encoder");

    inbox.file_opened();   // a camera mode change: the recording goes on in a new file
    rec.tick();
    check(engine.enc && engine.sets == 3, "a new file: a new encoder");
    engine.frame(0xff405060);
    s = taken(inbox);
    check(s.size() == 1 && s[0].sync, "the new file starts with a sync sample");

    inbox.set_recording(false);
    rec.tick();
    check(!engine.enc, "REC off: the engine lets go of the encoder");
    engine.frame(0xff000000);
    check(taken(inbox).empty(), "nothing after REC off");

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
