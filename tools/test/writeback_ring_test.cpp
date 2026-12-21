// Host test of display/writeback.hpp: the writeback buffers' states (WbRing)
// and which sizes the VOP2 writes (writeback_fits).
//   g++ -std=c++17 -I. -o writeback_ring_test tools/test/writeback_ring_test.cpp
#include <cstdio>
#include "display/writeback.hpp"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

using display::WbRing;

// One capture asked for and committed: its slot.
static int capture(WbRing& r, bool ok = true) {
    r.arm();
    const int i = r.attach();
    if (i >= 0) r.committed(ok);
    return i;
}

int main() {
    // Sizes: the screen's, narrower, its height or half of it.
    CHECK(display::writeback_fits(1920, 1080, 1920, 1080));
    CHECK(display::writeback_fits(960, 540, 1920, 1080));
    CHECK(display::writeback_fits(1280, 1080, 1920, 1080));
    CHECK(!display::writeback_fits(1280, 720, 1920, 1080));   // 720 of 1080: no
    CHECK(display::writeback_fits(1280, 720, 1280, 720));
    CHECK(!display::writeback_fits(1920, 1080, 1280, 720));   // wider than the screen
    CHECK(!display::writeback_fits(2560, 1440, 2560, 1440));  // above the VOP's 1080p
    CHECK(!display::writeback_fits(961, 540, 1920, 1080));    // odd: NV12
    CHECK(!display::writeback_fits(0, 0, 1920, 1080));

    WbRing r(3);
    // Nothing asked for: commits carry no capture (the live picture's cost).
    CHECK(r.attach() == -1);
    r.committed(true);
    CHECK(r.slots[0].st == WbRing::Free && r.seq == 0);
    // Asked for: the next commit only; a second commit at once (another
    // thread) carries none.
    r.arm();
    CHECK(r.attach() == 0);
    CHECK(r.attach() == -1);
    r.committed(true);
    CHECK(r.slots[0].st == WbRing::Writing && r.slots[0].seq == 1);
    CHECK(!r.armed);
    CHECK(r.attach() == -1);                     // one capture an arm()
    CHECK(r.take() == -1);                       // not written yet
    // A refused commit gives its slot back and asks the next one.
    r.arm();
    CHECK(r.attach() == 1);
    r.committed(false);
    CHECK(r.slots[1].st == WbRing::Free && r.armed);
    CHECK(r.attach() == 1); r.committed(true);
    CHECK(capture(r) == 2);
    CHECK(capture(r) == -1);                     // none free
    r.written(0); r.written(1); r.written(2);
    // The newest is taken, the older freed.
    CHECK(r.take() == 2);
    CHECK(r.slots[0].st == WbRing::Free && r.slots[1].st == WbRing::Free && r.slots[2].st == WbRing::Held);
    // Held: not reused until given back.
    r.armed = false;
    CHECK(capture(r) == 0);
    CHECK(capture(r) == 1);
    CHECK(capture(r) == -1);
    r.armed = false;
    r.release(2);
    CHECK(capture(r) == 2);
    // In order of their commits, whatever the slots.
    r.written(2); r.written(0);
    CHECK(r.take() == 2);
    CHECK(r.slots[1].st == WbRing::Writing);     // still being written: kept
    r.release(2);
    r.release(2);                                // twice: harmless
    CHECK(r.slots[2].st == WbRing::Free);
    r.written(1);
    CHECK(r.take() == 1);
    // committed() with nothing attached: nothing.
    WbRing e(2);
    e.committed(true);
    CHECK(e.slots[0].st == WbRing::Free && e.seq == 0);
    // No slots at all.
    WbRing z(0);
    z.arm();
    CHECK(z.attach() == -1 && z.take() == -1);

    if (fails) { std::printf("%d failed\n", fails); return 1; }
    std::printf("writeback_ring_test: all passed\n");
    return 0;
}
