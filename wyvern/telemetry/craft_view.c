/* A copy: the original is shared/craft_view.c in the wyvern repository. */
#include "craft_view.h"
#include "messages.h"

#include <math.h>
#include <string.h>

#define DEG 57.29578f

void craft_view_init(struct craft_view *v)
{
	memset(v, 0, sizeof(*v));
	v->left = v->rc_signal = -1;
	v->level = v->range_left = 255;
	v->g = v->power = NAN;
}

static void text(char *out, const uint8_t *p, int n)
{
	int i;

	for (i = 0; i < n && p[i]; i++)
		out[i] = p[i] < 32 || p[i] > 126 ? '?' : (char)p[i];
	out[i] = 0;
}

/* What ArduPilot does not say: its cells, from the voltage first seen. */
static int guess_cells(float volts)
{
	return volts < 2.5f ? 0 : (int)ceilf(volts / 4.4f);
}

static int from_autopilot(struct craft_view *v, const struct mav_frame *f, int64_t now)
{
	const uint8_t *p = f->pay;
	int i;

	switch (f->id) {
	case MSG_HEARTBEAT:
		v->armed = p[6] >> 7;
		v->wing = p[4] == 1 || (p[4] >= 19 && p[4] <= 25);       /* fixed wing, VTOL */
		v->ardupilot = p[5] == 3;
		v->armed_at = now;
		return 1;
	case MSG_ATTITUDE: {
		float yaw = mav_f(p + 12) * DEG;

		if (!isfinite(mav_f(p + 4)) || !isfinite(mav_f(p + 8)) || !isfinite(yaw))
			return 0;
		v->roll = mav_f(p + 4) * DEG;
		v->pitch = mav_f(p + 8) * DEG;
		v->heading = yaw < 0 ? yaw + 360 : yaw;
		v->attitude_at = v->heading_at = now;
		return 1;
	}
	case MSG_GLOBAL_POSITION_INT:
		v->lat = mav_i32(p + 4);
		v->lon = mav_i32(p + 8);
		v->altitude = mav_i32(p + 16) / 1000.0f;
		v->altitude_at = now;
		if (v->lat || v->lon)
			v->position_at = now;
		return 1;
	case MSG_GPS_RAW_INT:
		v->fix = p[28];
		v->sats = p[29] == 255 ? 0 : p[29];
		v->gps_at = now;
		return 1;
	case MSG_VFR_HUD:
		if (!isfinite(mav_f(p)) || !isfinite(mav_f(p + 4)) || !isfinite(mav_f(p + 12)))
			return 0;
		v->airspeed = mav_f(p);
		v->speed = mav_f(p + 4);
		v->climb = mav_f(p + 12);
		v->speed_at = v->climb_at = now;
		return 1;
	case MSG_SYS_STATUS:
		if (mav_u16(p + 14) == 0xffff)
			return 0;
		v->volts = mav_u16(p + 14) / 1000.0f;
		v->amps = mav_i16(p + 16) == -1 ? NAN : mav_i16(p + 16) < 0 ? 0 : mav_i16(p + 16) / 100.0f;   /* -1: no sensor */
		v->left = (int8_t)p[30];
		if (v->ardupilot && guess_cells(v->volts) > v->cells)
			v->cells = guess_cells(v->volts);
		v->battery_at = now;
		return 1;
	case MSG_BATTERY_STATUS:
		v->mah = mav_i32(p) < 0 ? 0 : mav_i32(p);
		if (!v->ardupilot) {
			for (i = 0; i < 10 && mav_u16(p + 10 + 2 * i) != 0xffff; i++)
				;
			v->cells = i;
		}
		return 1;
	case MSG_HOME_POSITION:
		v->home_lat = mav_i32(p);
		v->home_lon = mav_i32(p + 4);
		v->home_at = v->home_lat || v->home_lon ? now : 0;
		return 1;
	case MSG_RC_CHANNELS:
		v->rc_count = p[40] > 18 ? 18 : p[40];
		for (i = 0; i < 18; i++)
			v->rc[i] = mav_u16(p + 4 + 2 * i);
		v->rc_signal = p[41] == 255 ? -1 : (p[41] * 100 + 127) / 254;
		v->rc_at = now;
		return 1;
	case MSG_STATUSTEXT:
		v->text_severity = p[0];
		text(v->text, p + 1, 50);
		v->text_at = now;
		return 1;
	}
	return 0;
}

static int from_camera(struct craft_view *v, const struct mav_frame *f, int64_t now)
{
	const uint8_t *p = f->pay;
	int i, n, first;

	switch (f->id) {
	case MSG_WYVERN_CRAFT:
		v->rpm = mav_u32(p);
		v->g = mav_i16(p + 4) == 0x7fff ? NAN : mav_i16(p + 4) / 100.0f;
		v->severity = p[6];
		v->stall = p[7];
		text(v->mode, p + 8, 16);
		text(v->warning, p + 24, 60);
		for (v->motors = 0; v->motors < 8 && mav_u16(p + 84 + 2 * v->motors); v->motors++)
			v->motor_rpm[v->motors] = mav_u16(p + 84 + 2 * v->motors) * 10;
		v->craft_at = now;
		return 1;
	case MSG_WYVERN_AIR:
		v->kbps = mav_u32(p);
		v->power = mav_i16(p + 4) == 0x7fff ? NAN : mav_i16(p + 4) / 100.0f;
		v->mcs = p[6];
		v->width = p[7];
		v->range_left = p[8];
		v->temperature = (int8_t)p[9];
		v->reduced = p[12];
		v->night = p[13];
		v->signal_air = p[10];
		v->signal_ground = p[11];
		v->channel = p[14];
		v->cpu = p[15] ? p[15] - 1 : -1;   /* the air unit's, %; 0 sent: not known */
		v->air_at = now;
		return 1;
	case MSG_WYVERN_BOXES:
		first = p[169];
		n = p[168] - first;
		if (n > BOXES_PER_MESSAGE)
			n = BOXES_PER_MESSAGE;
		if (mav_u32(p) != v->boxes_seq || !first) {
			v->boxes_seq = mav_u32(p);
			v->boxes_n = 0;
		}
		v->model = mav_u16(p + 6);
		v->boxes_at = now;
		for (i = 0; i < n && v->boxes_n < VIEW_BOXES; i++) {
			struct view_box *b = &v->boxes[v->boxes_n++];

			b->x1 = mav_u16(p + 8 + 2 * i);
			b->y1 = mav_u16(p + 48 + 2 * i);
			b->x2 = mav_u16(p + 88 + 2 * i);
			b->y2 = mav_u16(p + 128 + 2 * i);
			b->score = p[170 + i];
			b->kind = p[190 + i];
		}
		return 1;
	}
	return 0;
}

int craft_view_frame(struct craft_view *v, const struct mav_frame *f, int64_t now)
{
	if (!f->checked)
		return 0;
	v->heard_at = now;
	if (f->comp == MAV_COMP_AUTOPILOT)
		return from_autopilot(v, f, now);
	if (f->comp == MAV_COMP_CAMERA_UNIT)
		return from_camera(v, f, now);
	if (f->comp == MAV_COMP_VRX && f->id == MSG_WYVERN_LINK) {
		v->loss = mav_u16(f->pay);
		v->gap = mav_u16(f->pay + 2);
		v->level = f->pay[4];
		v->signal_a = f->pay[5];
		v->signal_b = f->pay[6];
		v->link_at = now;
		return 1;
	}
	return 0;
}

int craft_view_home(const struct craft_view *v, int64_t now, float *metres, float *degrees)
{
	double north, east, way;

	if (!v->home_at || !view_fresh(v->position_at, now))
		return 0;
	north = (v->home_lat - (double)v->lat) * 0.011131949;
	east = (v->home_lon - (double)v->lon) * 0.011131949 * cos(v->lat / 1e7 / DEG);
	*metres = (float)hypot(north, east);
	way = atan2(east, north) * DEG - (view_fresh(v->heading_at, now) ? v->heading : 0);
	*degrees = (float)remainder(way, 360);
	return 1;
}
