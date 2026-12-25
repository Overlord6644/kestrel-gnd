/* fpvOS's screens and the flight instruments, as a picture: one source for
 * every screen, so they always show the same. pcpilot loads it as
 * fpvos_ui.dll and lays the picture over its video; kestrel-gnd on the VRX
 * links it in and lays it over its video plane (wyvern/hud/hud_fpvos.cpp).
 *
 * Everything is called from one thread, except fui_telemetry() and
 * fui_frame(), which may come from any. Times are microseconds of one
 * monotonic clock, the caller's. */
#ifndef FPVOS_UI_H
#define FPVOS_UI_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#if !defined(_WIN32)
#define FUI                            /* linked in: kestrel-gnd on the VRX */
#elif defined(FPVOS_UI_BUILD)
#define FUI __declspec(dllexport)      /* fpvos_ui.dll, pcpilot's */
#else
#define FUI __declspec(dllimport)
#endif

typedef enum { FUI_MENU, FUI_UP, FUI_DOWN, FUI_LEFT, FUI_RIGHT, FUI_ENTER, FUI_BACK } FuiKey;

/* What the program knows besides the telemetry. Unknown: 0, or as said. */
typedef struct {
	double mbps;
	int fps, width, height;
	int signal_a, signal_b;        /* percent, -1 unknown */
	int recording;
	const char *recording_name;    /* NULL: none */
	double battery_v;              /* unused on a PC: 0 */
	const char *version;
} FuiFacts;

/* A change made in the menu that the program has to carry out. What it
 * returns is shown to the pilot; NULL: not possible. */
typedef const char *(*FuiApply)(void *ctx, const char *id, int value);

/* One MAVLink frame for wyvern-air: a question, or a change of a setting. */
typedef void (*FuiSend)(void *ctx, const uint8_t *frame, int n);

/* assets: folder of the baked pictures and fonts; settings: the file the
 * menu's choices are kept in. 0: ready; -1: fui_error() says why. */
FUI int fui_open(const char *assets, const char *settings, FuiApply apply,
		 FuiSend send, void *ctx);
FUI const char *fui_error(void);
FUI void fui_close(void);

FUI void fui_telemetry(const uint8_t *datagram, int n, uint64_t now);
FUI void fui_frame(uint64_t now);                  /* a picture of the video was shown */
FUI void fui_facts(const FuiFacts *facts, uint64_t now);

/* The latency figures the goggles row shows: capture to the picture lit on
 * this screen, the median of the last second, in ms (<= 0: not known; "--"),
 * and beside it, when there is one, another screen's that shows this same
 * picture (peer_ms, named by label: "PC", the PC that shows this VRX's
 * output as a webcam or through a capture card). Both are drawn: the VRX's
 * HDMI and its webcam carry the same picture, and each viewer reads his own.
 * quality: 2 the clocks are proven, 1 doubtful (drawn amber), 0 unknown.
 * Gone stale after 2 s. */
typedef struct {
	float ms;
	int quality;
	const char *label;
	float peer_ms;
	int peer_quality;
	int peer_fps;      /* the pictures a second that screen shows, 0: not said */
} FuiLatency;
FUI void fui_latency(const FuiLatency *latency, uint64_t now);

/* What the program carries out of the menu's asks (FuiApply), besides the
 * camera's settings: FUI_CAN_* bits, said once after fui_open. Its rows are
 * shown only then (wyvern/fpvos/fpvos_menu.hpp); without fui_host, none.
 *   FUI_CAN_RECORD    "record": 1 starts a recording, 2 starts one with no
 *                     failure tone (Record on Arm asking again), 0 stops it.
 *                     DVR > Recording and Record on Arm; the recording's
 *                     state comes back in FuiFacts.
 *   FUI_CAN_KEYFRAME  "keyframe" (0): asks the camera for a keyframe. */
#define FUI_CAN_RECORD   1u
#define FUI_CAN_KEYFRAME 2u
FUI void fui_host(unsigned can);
/* A reading only the program has, for the menu's INFO: "vrx_temp", the
 * receiver's SoC in degrees C. NULL or "": not known. */
FUI void fui_info(const char *key, const char *value);
FUI void fui_key(FuiKey key, int repeat);
FUI int fui_menu_open(void);

/* Draws what is due. 1: the picture changed. */
FUI int fui_draw(uint64_t now);
/* 1920x1080, B G R A bytes, premultiplied; valid until the next fui_draw(). */
FUI const uint32_t *fui_pixels(void);
#define FUI_W 1920
#define FUI_H 1080

#ifdef __cplusplus
}
#endif
#endif
