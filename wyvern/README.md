# Wyvern on kestrel-gnd

This branch is gehee's kestrel-gnd (`next`) with Wyvern's additions on top:
the Eachine Sphere Link as a board, the OpenIPC camera's MAVLink telemetry,
the flight instruments, fpvOS's screens as a library for pcpilot, and the
VRX's screen as a USB webcam.

gehee's code stays his. Ours is either in this folder or, where kestrel-gnd
already has a place for that kind of thing, in that place; what we had to
change in his files is listed in [HOOKS.md](HOOKS.md), each line with why.

## Where things are

| Where | What |
|---|---|
| `wyvern/telemetry/` | the craft's MAVLink as wyvern-gnd hands it on (port 14570): `CraftFeed`, `craft_view` |
| `wyvern/instruments/` | horizon, speed and height tapes, compass, way home, the camera's detections; the ring map from MBTiles packs |
| `wyvern/hud/` | the OSD's parts that draw ours: the instruments, fpvOS's picture, the webcam's picture |
| `wyvern/fpvos/` | fpvOS's screens as a picture (`fpvos_ui.h`): linked in on the VRX, `fpvos_ui.dll` for pcpilot; `sources.cmake`, the one list both build |
| `wyvern/uvc/` | the USB webcam: the gadget's UVC function, its controls (`uvc_proto.hpp`) |
| `wyvern/screencam/` | the webcam's pictures: the display's writeback through the hardware JPEG encoder, or the GPU's |
| `wyvern/tests/` | our tests, run by ctest with gehee's (`tests.cmake`) |
| `wyvern/wyvern.cmake` | our parts, and the `WYVERN_*` lists CMakeLists.txt adds to its own |
| `bsp/sphere_link.cpp`, `platform/sphere_link.cpp`, `platform/sphere_link_panel.cpp`, `radio/rtp_*` | the Sphere Link, as gehee adds a board (`KESTREL_BOARD=spherelink`) |
| `display/writeback.*`, `hal/jpeg_encoder.hpp`, `hal/rockchip/mpp_jpeg.*` | the screen copied back by the display, JPEG on the VEPU: general, any Rockchip box |
| `radio/bb_none.cpp` | a build without the AR8030 client library |

## Rules

- gehee's drawing, layout and behaviour are not changed. The canopy's spots
  are filled with our readings (`Model::panel_rows`), his settings and
  screens are used as they are.
- When something needs his code to change, the change is a small, general
  hook, listed in HOOKS.md. General fixes (portability, a buffer size) are
  commits of their own, kept apart from ours.
- Every part of ours has its test here.

## Updating from gehee

```sh
wyvern/update.sh            # fetch his next, rebase this branch, build, test
```

It stops on a conflict and names the files; HOOKS.md says what each of ours
there does. The Sphere Link's binary and pcpilot's DLL are then built as
usual (`KESTREL_BOARD=spherelink`, and wyvern's `pc/fpvos`), and wyvern's
`versions.lock` names the commit they come from.
