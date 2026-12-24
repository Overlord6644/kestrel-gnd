/* The VRX's webcam pictures carry their times: an APP15 segment "WYVL" right
 * after the JPEG's SOI, written by kestrel-gnd (wyvern/screencam) and read
 * by pcpilot (pc/src/latency.c) on the raw JPEG, before it is decoded.
 * JPEG decoders skip APPn segments they do not know.
 *
 *   FF EF  len(2, = 36)  "WYVL"  version(1, = 1)  flags(1)
 *   seq(4)  cap_us(8)  composed_us(8)  jpeg_us(8)          big-endian
 *
 * Times are the VRX's CLOCK_MONOTONIC µs: cap_us the capture of the video
 * picture in it (the camera's, through wyvern-gnd's relay; 0: not known),
 * composed_us when video and OSD were put together, jpeg_us when the JPEG
 * was done. pcpilot maps them to its own clock with the clock sync it runs
 * with the VRX (shared/clocksync.h) over the same USB cable.
 *
 * Plain C, header only: kestrel (a copy in wyvern/latency/) and pcpilot. */
#ifndef WYVERN_JPEG_STAMP_H
#define WYVERN_JPEG_STAMP_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define JPEG_STAMP_LEN 38          /* the whole segment, marker included */

struct jpeg_stamp {
	uint32_t seq;
	uint64_t cap_us, composed_us, jpeg_us;
};

static inline void jpeg_stamp_be(uint8_t *p, uint64_t v, int n)
{
	int i;

	for (i = n - 1; i >= 0; i--, v >>= 8)
		p[i] = (uint8_t)v;
}

static inline uint64_t jpeg_stamp_get(const uint8_t *p, int n)
{
	uint64_t v = 0;
	int i;

	for (i = 0; i < n; i++)
		v = v << 8 | p[i];
	return v;
}

/* The segment into seg[JPEG_STAMP_LEN]. */
static inline void jpeg_stamp_make(uint8_t *seg, const struct jpeg_stamp *s)
{
	seg[0] = 0xff;
	seg[1] = 0xef;
	jpeg_stamp_be(seg + 2, JPEG_STAMP_LEN - 2, 2);
	memcpy(seg + 4, "WYVL", 4);
	seg[8] = 1;
	seg[9] = 0;
	jpeg_stamp_be(seg + 10, s->seq, 4);
	jpeg_stamp_be(seg + 14, s->cap_us, 8);
	jpeg_stamp_be(seg + 22, s->composed_us, 8);
	jpeg_stamp_be(seg + 30, s->jpeg_us, 8);
}

/* Found in the first segments of a JPEG: 0, else -1. */
static inline int jpeg_stamp_read(const uint8_t *j, size_t n, struct jpeg_stamp *s)
{
	size_t at = 2;
	int k;

	if (n < 4 || j[0] != 0xff || j[1] != 0xd8)
		return -1;
	for (k = 0; k < 8 && at + 4 <= n && j[at] == 0xff; k++) {
		size_t len = (size_t)jpeg_stamp_get(j + at + 2, 2);

		if (j[at + 1] == 0xef && len == JPEG_STAMP_LEN - 2 && at + JPEG_STAMP_LEN <= n &&
		    !memcmp(j + at + 4, "WYVL", 4) && j[at + 8] == 1) {
			s->seq = (uint32_t)jpeg_stamp_get(j + at + 10, 4);
			s->cap_us = jpeg_stamp_get(j + at + 14, 8);
			s->composed_us = jpeg_stamp_get(j + at + 22, 8);
			s->jpeg_us = jpeg_stamp_get(j + at + 30, 8);
			return 0;
		}
		if (j[at + 1] == 0xda || len < 2)        /* the picture data: no more segments */
			return -1;
		at += 2 + len;
	}
	return -1;
}
#endif
