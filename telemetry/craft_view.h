/* A copy: the original is shared/craft_view.h in the wyvern repository. */
/* What a screen shows of the craft and its link, put together from the MAVLink
 * telemetry (port 14570). The HDMI screen and pcpilot both use this. Times are
 * the caller's clock in us; 0: never heard. */
#ifndef WYVERN_CRAFT_VIEW_H
#define WYVERN_CRAFT_VIEW_H
#include <stdint.h>
#include "mavlink.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VIEW_FRESH 2000000       /* a value this old is not shown any more */
#define VIEW_BOXES 64

struct view_box { uint16_t x1, y1, x2, y2; uint8_t score, kind; };   /* 0..65535 of the picture */

struct craft_view {
	int64_t heard_at;                       /* any good frame */

	int64_t armed_at;       int armed, wing, ardupilot;
	int64_t attitude_at;    float roll, pitch;             /* degrees, nose up and right down positive */
	int64_t heading_at;     float heading;                 /* 0..360 */
	int64_t speed_at;       float speed, airspeed;         /* m/s */
	int64_t climb_at;       float climb;                   /* m/s */
	int64_t altitude_at;    float altitude;                /* m above home */
	int64_t gps_at;         int fix, sats;
	int64_t position_at;    int32_t lat, lon;              /* deg * 1e7 */
	int64_t home_at;        int32_t home_lat, home_lon;    /* kept once heard */
	int64_t battery_at;     float volts, amps; int mah, left, cells;   /* amps: NAN unknown; left %: -1 unknown */
	int64_t rc_at;          int rc_count, rc_signal; uint16_t rc[18];  /* signal %: -1 unknown */
	int64_t craft_at;       int rpm, severity, stall; float g;         /* g: NAN unknown */
	                        int motor_rpm[8], motors;                  /* each motor's rpm, FC order; 0 motors: none known */
	char mode[17], warning[61];
	int64_t text_at;        int text_severity; char text[51];

	int64_t air_at;         int kbps, mcs, width, range_left, temperature, reduced, night;
	                        int signal_air, signal_ground, channel, cpu;     /* %, 255: unknown; channel 0: unknown */
	float power;                                            /* dBm, NAN unknown */
	int64_t link_at;        int loss, gap, level, signal_a, signal_b;  /* level 255: no video */

	int64_t boxes_at;       int boxes_n, model; uint32_t boxes_seq;
	struct view_box boxes[VIEW_BOXES];
};

void craft_view_init(struct craft_view *v);
/* 1: a message a screen shows something of */
int craft_view_frame(struct craft_view *v, const struct mav_frame *f, int64_t now);

static inline int view_fresh(int64_t at, int64_t now) { return at && now - at < VIEW_FRESH; }
/* To home: metres, and degrees from the nose (right positive); 0: not known. */
int craft_view_home(const struct craft_view *v, int64_t now, float *metres, float *degrees);

#ifdef __cplusplus
}
#endif
#endif
