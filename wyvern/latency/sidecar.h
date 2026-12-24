/* The timing side channel, port 5602 (waybeam's "RTP sidecar").
 *
 * waybeam on the camera speaks it: SUBSCRIBE, FRAME (capture and encode
 * times of every frame), SYNC_REQ/SYNC_RESP (NTP-style, for the clock
 * offset). Its definition: waybeam documentation/RTP_SIDECAR_PROTOCOL.md.
 *
 * wyvern-gnd on the VRX relays it (gnd/latency/relay.c): it subscribes to the
 * camera, puts the camera's times on the VRX clock, and serves the same
 * protocol on the VRX to kestrel (127.0.0.1) and pcpilot (USB network).
 * So a client always has one remote clock: the one of the device it
 * subscribed to.
 *
 * The VRX adds message types of its own, from 16, outside waybeam's range:
 *   VRX_TIMES (16)   relay -> clients, one per frame: when its first RTP
 *                    packet reached the VRX, and how good the camera sync is
 *   REPORT    (17)   any screen -> relay -> the other screens, once a second:
 *                    the latency figure that screen shows. The VRX draws the
 *                    PC's figure in the picture it sends over HDMI or UVC,
 *                    and pcpilot shows the VRX's next to its own.
 *
 * All fields big-endian; read and written byte by byte below, so no packing
 * or alignment question between gcc, MinGW and g++. */
#ifndef WYVERN_SIDECAR_H
#define WYVERN_SIDECAR_H
#include <stdint.h>
#include <string.h>

#define SC_MAGIC        0x52545053u  /* "RTPS" */
#define SC_VERSION      1

#define SC_SUBSCRIBE    1            /* 8 bytes */
#define SC_FRAME        2            /* 52 bytes + trailers */
#define SC_SYNC_REQ     3            /* 16 bytes */
#define SC_SYNC_RESP    4            /* 32 bytes */
#define SC_VRX_TIMES    16           /* 32 bytes */
#define SC_REPORT       17           /* 28 bytes */

#define SC_SUB_WANT_PRE 0x01         /* SUBSCRIBE byte 6: early FRAMEs too */
#define SC_FLAG_PRE     0x20         /* FRAME flag: sent before the picture */
#define SC_FLAG_SENSOR  0x40         /* FRAME flag: the early one's sensor trailer follows (8 bytes) */

#define SC_FRAME_LEN    52
#define SC_TIMES_LEN    32
#define SC_REPORT_LEN   28
#define SC_SUB_TTL_US   5000000      /* a subscriber silent this long is gone */

static inline void sc_put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = (uint8_t)v; }
static inline void sc_put32(uint8_t *p, uint32_t v)
{
	sc_put16(p, (uint16_t)(v >> 16));
	sc_put16(p + 2, (uint16_t)v);
}
static inline void sc_put64(uint8_t *p, uint64_t v)
{
	sc_put32(p, (uint32_t)(v >> 32));
	sc_put32(p + 4, (uint32_t)v);
}
static inline uint16_t sc_get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t sc_get32(const uint8_t *p)
{
	return (uint32_t)sc_get16(p) << 16 | sc_get16(p + 2);
}
static inline uint64_t sc_get64(const uint8_t *p)
{
	return (uint64_t)sc_get32(p) << 32 | sc_get32(p + 4);
}

/* The 6-byte head of every message; returns its type, or -1 if not ours. */
static inline int sc_type(const uint8_t *p, int n)
{
	if (n < 6 || sc_get32(p) != SC_MAGIC || p[4] != SC_VERSION)
		return -1;
	return p[5];
}

static inline void sc_head(uint8_t *p, int type)
{
	sc_put32(p, SC_MAGIC);
	p[4] = SC_VERSION;
	p[5] = (uint8_t)type;
}

/* SUBSCRIBE: 8 bytes, byte 6 = SC_SUB_WANT_PRE or 0. */
static inline int sc_subscribe(uint8_t *p, int want_pre)
{
	sc_head(p, SC_SUBSCRIBE);
	p[6] = want_pre ? SC_SUB_WANT_PRE : 0;
	p[7] = 0;
	return 8;
}

static inline int sc_sync_req(uint8_t *p, uint64_t t1)
{
	sc_head(p, SC_SYNC_REQ);
	p[6] = p[7] = 0;
	sc_put64(p + 8, t1);
	return 16;
}

static inline int sc_sync_resp(uint8_t *p, const uint8_t *req, uint64_t t2, uint64_t t3)
{
	sc_head(p, SC_SYNC_RESP);
	p[6] = p[7] = 0;
	memcpy(p + 8, req + 8, 8);            /* t1, verbatim */
	sc_put64(p + 16, t2);
	sc_put64(p + 24, t3);
	return 32;
}

/* FRAME: the fields a screen needs (offsets of waybeam's RtpSidecarFrame). */
struct sc_frame {
	uint8_t flags;
	uint32_t ssrc, rtp_ts;
	uint64_t frame_id, ready_us, capture_us, last_pkt_us;
	uint16_t seq_first, seq_count;
	/* SC_FLAG_SENSOR's: the AE's shutter, row 0 to the last row (0: not said) */
	uint32_t exposure_us, readout_us;
};

static inline int sc_frame_read(const uint8_t *p, int n, struct sc_frame *f)
{
	if (n < SC_FRAME_LEN || sc_type(p, n) != SC_FRAME)
		return -1;
	f->flags = p[7];
	f->ssrc = sc_get32(p + 8);
	f->rtp_ts = sc_get32(p + 12);
	f->frame_id = sc_get64(p + 16);
	f->ready_us = sc_get64(p + 24);
	f->seq_first = sc_get16(p + 32);
	f->seq_count = sc_get16(p + 34);
	f->capture_us = sc_get64(p + 36);
	f->last_pkt_us = sc_get64(p + 44);
	f->exposure_us = f->readout_us = 0;
	if ((f->flags & SC_FLAG_SENSOR) && n >= SC_FRAME_LEN + 8) {
		f->exposure_us = sc_get32(p + SC_FRAME_LEN);
		f->readout_us = sc_get32(p + SC_FRAME_LEN + 4);
	}
	return 0;
}

/* Rewrite the three times of a FRAME in place (the relay's clock change);
 * the trailers after byte 52 are left as they are. */
static inline void sc_frame_times(uint8_t *p, uint64_t ready, uint64_t capture, uint64_t last)
{
	sc_put64(p + 24, ready);
	sc_put64(p + 36, capture);
	sc_put64(p + 44, last);
}

/* VRX_TIMES, 32 bytes. */
struct sc_times {
	uint32_t ssrc, rtp_ts;
	uint64_t rx_us;          /* first RTP packet of the frame at the VRX, VRX clock */
	int32_t sync_err_us;     /* camera clock: proven error bound; -1 unknown */
	uint16_t sync_age_ms;    /* since the last good exchange, saturating */
};

static inline int sc_times_write(uint8_t *p, const struct sc_times *t)
{
	sc_head(p, SC_VRX_TIMES);
	p[6] = p[7] = 0;
	sc_put32(p + 8, t->ssrc);
	sc_put32(p + 12, t->rtp_ts);
	sc_put64(p + 16, t->rx_us);
	sc_put32(p + 24, (uint32_t)t->sync_err_us);
	sc_put16(p + 28, t->sync_age_ms);
	p[30] = p[31] = 0;
	return SC_TIMES_LEN;
}

static inline int sc_times_read(const uint8_t *p, int n, struct sc_times *t)
{
	if (n < SC_TIMES_LEN || sc_type(p, n) != SC_VRX_TIMES)
		return -1;
	t->ssrc = sc_get32(p + 8);
	t->rtp_ts = sc_get32(p + 12);
	t->rx_us = sc_get64(p + 16);
	t->sync_err_us = (int32_t)sc_get32(p + 24);
	t->sync_age_ms = sc_get16(p + 28);
	return 0;
}

/* REPORT, 28 bytes: the figure a screen shows. */
enum sc_source {
	SC_SRC_NONE = 0,
	SC_SRC_VRX = 1,          /* kestrel, the VRX's own output (HDMI, goggles) */
	SC_SRC_PC_USB = 2,       /* pcpilot, the camera's stream through the VRX */
	SC_SRC_PC_WIFI = 3,      /* pcpilot, straight from the camera */
	SC_SRC_PC_HDMI = 4,      /* pcpilot, the VRX's HDMI through a capture card */
	SC_SRC_PC_UVC = 5,       /* pcpilot, the VRX as a webcam */
};
enum sc_kind { SC_C2D = 0, SC_C2A = 1, SC_G2G = 2 };  /* to decoded, to lit, glass to glass */
enum sc_quality { SC_Q_NONE = 0, SC_Q_DOUBT = 1, SC_Q_GOOD = 2 };

struct sc_report {
	uint8_t source, kind, quality;
	uint32_t median_us, p95_us; /* over the last second */
	uint32_t err_us;            /* proven clock error behind it */
	uint16_t frames;            /* samples in that second */
	uint32_t seq;               /* increments with each report */
};

static inline int sc_report_write(uint8_t *p, const struct sc_report *r)
{
	sc_head(p, SC_REPORT);
	p[6] = r->source;
	p[7] = r->kind;
	p[8] = r->quality;
	p[9] = 0;
	sc_put16(p + 10, r->frames);
	sc_put32(p + 12, r->median_us);
	sc_put32(p + 16, r->p95_us);
	sc_put32(p + 20, r->err_us);
	sc_put32(p + 24, r->seq);
	return SC_REPORT_LEN;
}

static inline int sc_report_read(const uint8_t *p, int n, struct sc_report *r)
{
	if (n < SC_REPORT_LEN || sc_type(p, n) != SC_REPORT)
		return -1;
	r->source = p[6];
	r->kind = p[7];
	r->quality = p[8];
	r->frames = sc_get16(p + 10);
	r->median_us = sc_get32(p + 12);
	r->p95_us = sc_get32(p + 16);
	r->err_us = sc_get32(p + 20);
	r->seq = sc_get32(p + 24);
	return 0;
}

/* The OSD label of a source: "VRX", "PC", ... */
static inline const char *sc_source_name(int s)
{
	switch (s) {
	case SC_SRC_VRX: return "VRX";
	case SC_SRC_PC_USB: return "PC USB";
	case SC_SRC_PC_WIFI: return "PC WIFI";
	case SC_SRC_PC_HDMI: return "PC HDMI";
	case SC_SRC_PC_UVC: return "PC UVC";
	}
	return "";
}
#endif
