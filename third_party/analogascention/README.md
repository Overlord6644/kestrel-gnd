# AnalogAscention's engine

The analog 5.8 GHz receiver's engine from [AnalogAscention](https://github.com/abdukir/AnalogAscention)
(GPL-3.0-or-later, `LICENSE`), at commit bcb07a7 (2026-12-18, release v0.1.0-beta9, its `main`): `engine/aa_engine.{c,h}`,
`engine/ardsp.{c,h}` as committed (its `frame_v3.inc` is not taken: `ardsp.c` has it spliced in, and at this commit
`ardsp.c` is the newer of the two - the colour gate's strong-signal thresholds are only in `ardsp.c`), the DMA stream's
stage 1 (`engine/frame_dma.inc`, `dma_wide.inc`, `dma_audio.inc`, `dma_l45.inc`, which `ardsp.c` includes, and
`engine/dma_tl.{c,h}`, `dma_tl4.{c,h}`, `dma_l5.h`), the fast decoder (`engine/aa_fast.{c,h}`, `engine/aaf.{c,h}`),
`engine/aa_latdbg.{c,h}`, `engine/aa_rxlog.{c,h}` and `engine/arlink_uapi.h` (ar_libre's driver interface, unchanged).
They are built as its Makefile builds them: `-O3 -ffast-math`, `aaf.c` without `-ffast-math` (its reference arithmetic
models the CPU's half-precision floats exactly).

Since v0.1.0-beta8 (the copy before, at 3f592df), as its `CHANGELOG.md` has it - in the fast decoder (`aaf.c`,
`aa_fast.c`), the reception log and a few lines of `aa_engine.c` and `ardsp.{c,h}`; `aa_engine.h` is unchanged:
- no stutter on a weak signal: a field is no longer up to 105 ms late when the vertical sync is found again, and a long
  fade (more than 12 rows) or the moment after a lost lock shows the live, noisy picture instead of the last one
  standing still for up to the fade hold time (`AAF_FLUID` in the environment, default 7; 0 the old behaviour);
- no torn bands after a sync drop-out: a lock is kept when a stretch of 25 or more lines of a field has no sync pulse
  found (before, the lock was lost in every field after one loss, for up to 2 s at a time);
- no bursts of white sparkles twice a second: the read phase's drift is followed between checks while the picture has
  its vertical lock (by CapnBry);
- the field parity from the first field after a lock (the fields were swapped for the first 60 ms after most locks),
  and the right levels sooner after a channel change;
- the fade hold: a fade is an 8 dB C/N drop, and short runs of held rows are filled from the lines next to them (by
  CapnBry);
- the reception log's three fast-decoder columns (`held_rows`, `sync_miss_run`, `sync_miss_line`; kestrel-gnd does not
  start the log).
The API is the same as at 3f592df, and at the copies before it only grew: nothing kestrel-gnd calls changed.

Not taken: its copy of ar_libre's client library (`engine/arlink.c`). The engine runs on the client kestrel-gnd
already links (ar_libre's `libar8030_client`), which has the three calls AnalogAscention added to its copy
(`arlink_post`, `arlink_set_heartbeat`, `arlink_devfd`) from ar_libre's `analog-native` branch on. `arlink.h` here is
that library's header. The engine calls no other function of it than before. (Its copy's change since beta4 - its
timed waits on the monotonic clock instead of the wall clock - is that library's business, not the engine's.)

Not changed for kestrel-gnd: the files are AnalogAscention's as they are. What kestrel-gnd needs (HD and analog in
one process) is AnalogAscention's own now: each `aa_start()` starts from scratch (queue, sequence counters, threads,
counters, gain, search, the receive filter, the AFC and the narrow filter's AUTO), `aa_stop()` closes the sample
socket (without that, arlink.ko stays in use and the radio cannot be reloaded for HD), frees the demodulator, joins
each thread once and may be called again, and a start that fails after connecting lets the radio go (see
`aa_engine.h`). AnalogAscention tests it with `engine/tests/restart_test.c` (`make apptest`).

kestrel-gnd's side is `analog/` (the receiver: the radio switch, the engine, its fields to the renderer) and
`system/gnd/analog.hpp` (the part the HUD sees).
